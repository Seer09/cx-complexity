#include "cx/cx.hpp"

#include "core/bitio.hpp"
#include "models/models.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

int failures = 0;
int checks = 0;

#define CHECK(condition)                                                         \
    do {                                                                         \
        ++checks;                                                                \
        if (!(condition)) {                                                      \
            ++failures;                                                          \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  "         \
                      << #condition << "\n";                                    \
        }                                                                        \
    } while (false)

std::vector<std::uint8_t> make_thue_morse(std::size_t size) {
    std::vector<std::uint8_t> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::uint8_t>(std::popcount(i) & 1u);
    }
    return data;
}

std::vector<std::uint8_t> make_periodic(std::size_t size, std::size_t period) {
    std::vector<std::uint8_t> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::uint8_t>((i % period) * 17 + 3);
    }
    return data;
}

std::vector<std::uint8_t> make_random(std::size_t size, std::uint32_t seed) {
    std::vector<std::uint8_t> data(size);
    std::uint32_t state = seed;
    for (std::uint8_t& byte : data) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<std::uint8_t>(state >> 24);
    }
    return data;
}

std::vector<std::uint8_t> bytes_of(std::string_view text) {
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

const cx::Measure* find_measure(const cx::Report& report, std::string_view id) {
    const auto found = std::find_if(
        report.measures.begin(), report.measures.end(),
        [&](const cx::Measure& measure) { return measure.id == id; });
    return found == report.measures.end() ? nullptr : &*found;
}

void check_measure(const cx::Report& report,
                   std::string_view id,
                   double expected,
                   double epsilon,
                   const char* label) {
    ++checks;
    const cx::Measure* measure = find_measure(report, id);
    if (measure == nullptr || std::abs(measure->value - expected) > epsilon) {
        ++failures;
        std::cerr << "FAIL " << label << "  measure " << id << " expected "
                  << expected;
        if (measure != nullptr) {
            std::cerr << " got " << measure->value;
        } else {
            std::cerr << " (missing)";
        }
        std::cerr << "\n";
    }
}

void push_le(std::vector<std::uint8_t>& bytes, std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i) {
        bytes.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
    }
}

void test_bit_io() {
    cx::detail::BitWriter writer;
    writer.put_bits(0b101101u, 6);
    writer.put_bits(0x3Au, 8);
    const std::vector<std::uint8_t> bytes = writer.take();
    CHECK(bytes.size() == 2);
    cx::detail::BitReader reader(bytes);
    CHECK(reader.get_bits(6) == 0b101101u);
    CHECK(reader.get_bits(8) == 0x3Au);
}

void test_arithmetic_coder() {
    const std::array<std::uint32_t, 5> cumulative = {0, 1, 3, 6, 10};
    const std::vector<unsigned> symbols = {0, 1, 2, 3, 3, 2, 1, 0, 2, 2, 2, 1, 3};
    cx::detail::ArithmeticEncoder encoder;
    for (unsigned symbol : symbols) {
        encoder.encode(cumulative[symbol], cumulative[symbol + 1], 10);
    }
    const std::vector<std::uint8_t> payload = encoder.finish();
    CHECK(!payload.empty());

    cx::detail::ArithmeticDecoder decoder(payload);
    for (unsigned expected : symbols) {
        const std::uint32_t target = decoder.target(10);
        unsigned symbol = 0;
        while (symbol < 3 && target >= cumulative[symbol + 1]) {
            ++symbol;
        }
        CHECK(symbol == expected);
        decoder.decode(cumulative[symbol], cumulative[symbol + 1], 10);
    }
}

void test_roundtrip(cx::ModelSpec spec, const std::vector<std::uint8_t>& data,
                    const char* label) {
    const cx::detail::EncodedModel encoded = cx::detail::encode_model(spec, data);
    CHECK(encoded.bytes.size() >= encoded.header_bytes);
    const cx::detail::DecodedModel decoded = cx::detail::decode_model(encoded.bytes);
    ++checks;
    if (decoded.data != data) {
        ++failures;
        std::cerr << "FAIL roundtrip " << label << " size " << data.size()
                  << " model " << cx::detail::model_label(spec) << " (" << spec.order
                  << ")\n";
    }
    const cx::Bound bound = cx::bits(spec, data);
    CHECK(bound.total_bits == encoded.bytes.size() * 8u);
    CHECK(bound.model_bits + bound.data_bits == bound.total_bits);
    CHECK(bound.model_bits == encoded.header_bytes * 8u);
}

std::uint64_t naive_lz76(const std::vector<std::uint8_t>& data) {
    std::size_t position = 0;
    std::uint64_t phrases = 0;
    while (position < data.size()) {
        std::size_t best = 0;
        for (std::size_t start = 0; start < position; ++start) {
            std::size_t length = 0;
            while (start + length < position && position + length < data.size() &&
                   data[start + length] == data[position + length]) {
                ++length;
            }
            best = std::max(best, length);
        }
        const std::size_t phrase =
            std::min(best + 1, data.size() - position);
        position += phrase;
        ++phrases;
    }
    return phrases;
}

void test_lz76() {
    for (std::size_t length = 0; length <= 12; ++length) {
        const std::size_t combinations = std::size_t{1} << length;
        for (std::size_t mask = 0; mask < combinations; ++mask) {
            std::vector<std::uint8_t> data(length);
            for (std::size_t i = 0; i < length; ++i) {
                data[i] = static_cast<std::uint8_t>((mask >> i) & 1u);
            }
            const std::uint64_t expected = naive_lz76(data);
            const std::uint64_t actual = cx::detail::lz76_phrase_count(data);
            ++checks;
            if (expected != actual) {
                ++failures;
                std::cerr << "FAIL lz76 length " << length << " mask " << mask
                          << ": " << actual << " vs " << expected << "\n";
                return;
            }
        }
    }
    CHECK(cx::detail::lz76_phrase_count(std::vector<std::uint8_t>{}) == 0);
}

void test_models() {
    const std::vector<std::vector<std::uint8_t>> samples = {
        {},
        {0},
        {255},
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0, 255, 0, 255, 17, 17, 17, 17, 255, 0},
        make_periodic(4096, 7),
        make_thue_morse(4096),
        make_random(4096, 7),
    };
    const std::vector<cx::ModelSpec> specs = {
        {cx::ModelId::stored, 0},
        {cx::ModelId::order_k, 0},
        {cx::ModelId::order_k, 1},
        {cx::ModelId::order_k, 4},
        {cx::ModelId::order_k, 8},
        {cx::ModelId::lzss, 0},
        {cx::ModelId::lz78, 0},
        {cx::ModelId::lz76, 0},
        {cx::ModelId::ppm, 0},
        {cx::ModelId::ppm, 1},
        {cx::ModelId::ppm, 4},
        {cx::ModelId::ppm, 6},
        {cx::ModelId::mix, 0},
    };
    for (const auto& sample : samples) {
        for (const auto& spec : specs) {
            test_roundtrip(spec, sample, "sample");
        }
    }

    const std::vector<std::uint8_t> plain = make_random(64, 1);
    const cx::Bound stored = cx::bits({cx::ModelId::stored, 0}, plain);
    CHECK(stored.total_bits == 13u * 8u + plain.size() * 8u);
    CHECK(stored.model_bits == 13u * 8u);
    CHECK(stored.data_bits == plain.size() * 8u);

    std::vector<std::uint8_t> corrupt = cx::detail::encode_model(
        {cx::ModelId::lzss, 0}, plain).bytes;
    corrupt[0] = 'Z';
    bool threw = false;
    try {
        (void)cx::detail::decode_model(corrupt);
    } catch (const cx::Error&) {
        threw = true;
    }
    CHECK(threw);

    CHECK(cx::detail::lz78_phrase_count({}) == 0);
    const std::vector<std::uint8_t> abab = {'A', 'B', 'A', 'B', 'A', 'B'};
    CHECK(cx::detail::lz78_phrase_count(abab) == 3);

    bool lz76_limit_threw = false;
    try {
        const std::vector<std::uint8_t> too_large(
            static_cast<std::size_t>(cx::detail::kLz76Limit) + 1, 0);
        (void)cx::bits({cx::ModelId::lz76, 0}, too_large);
    } catch (const cx::Error&) {
        lz76_limit_threw = true;
    }
    CHECK(lz76_limit_threw);

    bool ppm_limit_threw = false;
    try {
        const std::vector<std::uint8_t> too_large(
            static_cast<std::size_t>(cx::detail::kPpmLimit) + 1, 0);
        (void)cx::bits({cx::ModelId::ppm, 4}, too_large);
    } catch (const cx::Error&) {
        ppm_limit_threw = true;
    }
    CHECK(ppm_limit_threw);

    bool mix_limit_threw = false;
    try {
        const std::vector<std::uint8_t> too_large(
            static_cast<std::size_t>(cx::detail::kMixLimit) + 1, 0);
        (void)cx::bits({cx::ModelId::mix, 0}, too_large);
    } catch (const cx::Error&) {
        mix_limit_threw = true;
    }
    CHECK(mix_limit_threw);

    bool ppm_order_threw = false;
    try {
        (void)cx::bits({cx::ModelId::ppm, 7}, std::vector<std::uint8_t>{1, 2, 3});
    } catch (const cx::Error&) {
        ppm_order_threw = true;
    }
    CHECK(ppm_order_threw);

    std::vector<std::uint8_t> bad_ppm =
        cx::detail::encode_model({cx::ModelId::ppm, 2}, plain).bytes;
    bad_ppm[4] = 7;
    bool bad_ppm_threw = false;
    try {
        (void)cx::detail::decode_model(bad_ppm);
    } catch (const cx::Error&) {
        bad_ppm_threw = true;
    }
    CHECK(bad_ppm_threw);

    std::vector<std::uint8_t> bad_mix =
        cx::detail::encode_model({cx::ModelId::mix, 0}, plain).bytes;
    bad_mix[4] = 1;
    bool bad_mix_threw = false;
    try {
        (void)cx::detail::decode_model(bad_mix);
    } catch (const cx::Error&) {
        bad_mix_threw = true;
    }
    CHECK(bad_mix_threw);

    std::vector<std::uint8_t> truncated_lz76 =
        cx::detail::encode_model({cx::ModelId::lz76, 0}, plain).bytes;
    truncated_lz76.resize(13);
    bool truncated_lz76_threw = false;
    try {
        (void)cx::detail::decode_model(truncated_lz76);
    } catch (const cx::Error&) {
        truncated_lz76_threw = true;
    }
    CHECK(truncated_lz76_threw);
}

void test_analysis() {
    const auto periodic = make_periodic(4096, 16);
    const auto random = make_random(4096, 99);
    const auto tm = make_thue_morse(4096);

    const cx::Report periodic_report = cx::analyze_bytes("periodic", periodic);
    const cx::Report random_report = cx::analyze_bytes("random", random);
    const cx::Report tm_report = cx::analyze_bytes("thue-morse", tm);
    CHECK(periodic_report.bounds.size() == 7);
    CHECK(!periodic_report.best_model.empty());
    CHECK(periodic_report.profile.size() >= 3);
    CHECK(periodic_report.profile.front().blocks > periodic_report.profile.back().blocks);
    const cx::Report partial_profile_report =
        cx::analyze_bytes("partial", make_periodic(1000, 7));
    CHECK(!partial_profile_report.profile.empty());
    CHECK(partial_profile_report.profile.front().blocks == 1000);
    for (const cx::ScalePoint& point : periodic_report.profile) {
        CHECK(std::isfinite(point.bits_per_symbol));
        CHECK(point.blocks > 0);
        CHECK(point.unique_blocks <= point.blocks);
    }

    const auto best_bits = [](const cx::Report& report) {
        const auto found = std::find_if(
            report.bounds.begin(), report.bounds.end(),
            [&](const cx::Bound& bound) { return bound.model == report.best_model; });
        return found == report.bounds.end() ? 0ull : found->total_bits;
    };
    CHECK(best_bits(periodic_report) < best_bits(random_report));
    CHECK(best_bits(tm_report) < best_bits(random_report));
    CHECK(best_bits(periodic_report) < periodic.size() * 8u);

    for (const cx::Report* report : {&periodic_report, &tm_report, &random_report}) {
        const cx::Measure* effective = find_measure(*report, "effective_complexity_proxy");
        CHECK(effective != nullptr);
        if (effective != nullptr) {
            CHECK(std::isfinite(effective->value) && effective->value >= 0.0);
        }
        const cx::Measure* scale = find_measure(*report, "two_part_profile_scale");
        CHECK(scale != nullptr);
        if (scale != nullptr) {
            CHECK(scale->value >= 1.0);
        }
    }

    const std::string json = cx::to_json(random_report);
    CHECK(json.find("\"schema\": \"cx.report.v1\"") != std::string::npos);
    CHECK(json.find("\"bounds\"") != std::string::npos);
    const std::string svg = cx::to_svg(random_report);
    CHECK(svg.find("<svg") == 0);
    CHECK(svg.find("multi-scale profile") != std::string::npos);
    const std::string text = cx::to_text(random_report);
    CHECK(text.find("best upper bound") != std::string::npos);

    const auto text_report = cx::analyze_bytes("hello", std::vector<std::uint8_t>{
        'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd'});
    CHECK(text_report.domain == "text");

    const std::vector<std::uint8_t> empty;
    const cx::Report empty_report = cx::analyze_bytes("empty", empty);
    CHECK(empty_report.bounds.size() == 7);
    CHECK(empty_report.profile.empty());
    CHECK(!empty_report.warnings.empty());
}

void test_ncd() {
    const auto base = make_periodic(2048, 13);
    auto similar = base;
    for (std::size_t i = 0; i < similar.size(); i += 31) {
        similar[i] = static_cast<std::uint8_t>(similar[i] ^ 1u);
    }
    const auto other = make_random(2048, 123);
    const double self = cx::ncd(base, base);
    const double close = cx::ncd(base, similar);
    const double far = cx::ncd(base, other);
    CHECK(self <= 0.2);
    CHECK(close < far);
    CHECK(self <= close);

    const std::vector<std::uint8_t> empty;
    CHECK(cx::ncd(empty, empty) == 0.0);
    CHECK(cx::ncd(empty, base) == 1.0);
}

void test_adapters() {
    cx::AnalyzeOptions options;
    options.include_profile = false;

    const std::string prose =
        "The quick brown fox\njumps over the lazy dog.\n";
    options.domain = cx::Domain::text;
    const cx::Report text_report =
        cx::analyze_bytes("sample.txt", bytes_of(prose), options);
    CHECK(text_report.domain == "text");
    check_measure(text_report, "text_characters", 45.0, 1e-9, "text");
    check_measure(text_report, "text_lines", 2.0, 1e-9, "text");
    check_measure(text_report, "text_words", 9.0, 1e-9, "text");
    check_measure(text_report, "text_unique_words", 9.0, 1e-9, "text");
    check_measure(text_report, "text_word_entropy", 3.169925001, 1e-6, "text");
    CHECK(cx::to_json(text_report).find("\"id\": \"text_words\"") !=
          std::string::npos);

    const std::string code =
        "int main() {\n  // comment\n  return 0;\n}\n";
    const cx::Report source_report =
        cx::analyze_bytes("sample.cpp", bytes_of(code));
    CHECK(source_report.domain == "source");
    check_measure(source_report, "source_tokens", 9.0, 1e-9, "source");
    check_measure(source_report, "source_unique_tokens", 9.0, 1e-9, "source");
    check_measure(source_report, "source_comment_ratio", 0.25, 1e-9, "source");
    check_measure(source_report, "source_max_nesting", 1.0, 1e-9, "source");
    check_measure(source_report, "source_keyword_share", 2.0 / 3.0, 1e-9,
                  "source");

    options.domain = cx::Domain::time_series;
    const cx::Report series_report =
        cx::analyze_bytes("series.csv", bytes_of("1, 2, 3, 4"), options);
    CHECK(series_report.domain == "time-series");
    check_measure(series_report, "series_values", 4.0, 1e-9, "series");
    check_measure(series_report, "series_mean", 2.5, 1e-9, "series");
    check_measure(series_report, "series_stddev", std::sqrt(1.25), 1e-9,
                  "series");
    check_measure(series_report, "series_range", 3.0, 1e-9, "series");
    check_measure(series_report, "series_lag1_autocorrelation", 0.25, 1e-9,
                  "series");
    check_measure(series_report, "series_trend_slope", 1.0, 1e-9, "series");
    check_measure(series_report, "series_mean_abs_difference", 1.0, 1e-9,
                  "series");
    check_measure(series_report, "series_zero_crossing_rate", 0.0, 1e-9,
                  "series");

    const cx::Report constant_series =
        cx::analyze_bytes("constant.csv", bytes_of("5 5 5 5"), options);
    check_measure(constant_series, "series_lag1_autocorrelation", 1.0, 1e-9,
                  "constant series");
    check_measure(constant_series, "series_stddev", 0.0, 1e-9,
                  "constant series");

    bool series_threw = false;
    try {
        (void)cx::analyze_bytes("bad-series", bytes_of("1, nope"), options);
    } catch (const cx::Error&) {
        series_threw = true;
    }
    CHECK(series_threw);

    options.domain = cx::Domain::graph;
    const cx::Report graph_report =
        cx::analyze_bytes("triangle.txt", bytes_of("a b\nb c\nc a\n"), options);
    CHECK(graph_report.domain == "graph");
    check_measure(graph_report, "graph_nodes", 3.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_edges", 3.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_unique_edges", 3.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_duplicate_edges", 0.0, 1e-9,
                  "triangle");
    check_measure(graph_report, "graph_self_loops", 0.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_components", 1.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_density", 1.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_average_degree", 2.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_max_degree", 2.0, 1e-9, "triangle");
    check_measure(graph_report, "graph_degree_entropy", 0.0, 1e-9, "triangle");

    const cx::Report messy_graph = cx::analyze_bytes(
        "messy.txt", bytes_of("# comment\na b\nb a\na a\nb c\n"), options);
    check_measure(messy_graph, "graph_nodes", 3.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_edges", 4.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_unique_edges", 3.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_duplicate_edges", 1.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_self_loops", 1.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_components", 1.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_density", 2.0 / 3.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_average_degree", 2.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_max_degree", 3.0, 1e-9, "messy");
    check_measure(messy_graph, "graph_degree_entropy",
                  std::log2(3.0), 1e-9, "messy");

    const cx::Report duplicate_loop =
        cx::analyze_bytes("loop.txt", bytes_of("a a\na a\n"), options);
    check_measure(duplicate_loop, "graph_nodes", 1.0, 1e-9, "duplicate loop");
    check_measure(duplicate_loop, "graph_edges", 2.0, 1e-9,
                  "duplicate loop");
    check_measure(duplicate_loop, "graph_unique_edges", 1.0, 1e-9,
                  "duplicate loop");
    check_measure(duplicate_loop, "graph_duplicate_edges", 1.0, 1e-9,
                  "duplicate loop");
    check_measure(duplicate_loop, "graph_self_loops", 1.0, 1e-9,
                  "duplicate loop");
    check_measure(duplicate_loop, "graph_max_degree", 2.0, 1e-9,
                  "duplicate loop");
    check_measure(duplicate_loop, "graph_average_degree", 2.0, 1e-9,
                  "duplicate loop");

    const cx::Report disconnected =
        cx::analyze_bytes("pairs.txt", bytes_of("a b\nc d\n"), options);
    check_measure(disconnected, "graph_nodes", 4.0, 1e-9, "disconnected");
    check_measure(disconnected, "graph_components", 2.0, 1e-9,
                  "disconnected");
    check_measure(disconnected, "graph_density", 1.0 / 3.0, 1e-9,
                  "disconnected");

    bool graph_threw = false;
    try {
        (void)cx::analyze_bytes("bad-graph", bytes_of("a b c"), options);
    } catch (const cx::Error&) {
        graph_threw = true;
    }
    CHECK(graph_threw);

    options.domain = cx::Domain::expression;
    const cx::Report expression_report =
        cx::analyze_bytes("expr", bytes_of("E = m*c^2"), options);
    CHECK(expression_report.domain == "expression");
    check_measure(expression_report, "expr_nodes", 7.0, 1e-9, "expression");
    check_measure(expression_report, "expr_depth", 4.0, 1e-9, "expression");
    check_measure(expression_report, "expr_operators", 3.0, 1e-9, "expression");
    check_measure(expression_report, "expr_variables", 3.0, 1e-9, "expression");
    check_measure(expression_report, "expr_tokens", 7.0, 1e-9, "expression");

    bool malformed_threw = false;
    try {
        (void)cx::analyze_bytes("bad", bytes_of("2+"), options);
    } catch (const cx::Error&) {
        malformed_threw = true;
    }
    CHECK(malformed_threw);

    const std::vector<std::uint8_t> pgm = {
        'P', '5', '\n', '2', ' ', '2', '\n', '2', '5', '5', '\n',
        0, 0, 255, 255};
    const cx::Report image_report =
        cx::analyze_bytes("sample.pgm", pgm);
    CHECK(image_report.domain == "image");
    check_measure(image_report, "image_width", 2.0, 1e-9, "image");
    check_measure(image_report, "image_height", 2.0, 1e-9, "image");
    check_measure(image_report, "image_channels", 1.0, 1e-9, "image");
    check_measure(image_report, "image_pixel_entropy", 1.0, 1e-9, "image");
    check_measure(image_report, "image_edge_density", 0.5, 1e-9, "image");

    std::vector<std::uint8_t> bmp;
    bmp.push_back('B');
    bmp.push_back('M');
    push_le(bmp, 70, 4);
    push_le(bmp, 0, 4);
    push_le(bmp, 54, 4);
    push_le(bmp, 40, 4);
    push_le(bmp, 2, 4);
    push_le(bmp, 2, 4);
    push_le(bmp, 1 | (24u << 16), 4);
    push_le(bmp, 0, 4);
    push_le(bmp, 16, 4);
    push_le(bmp, 0, 4);
    push_le(bmp, 0, 4);
    push_le(bmp, 0, 4);
    push_le(bmp, 0, 4);
    const std::uint8_t green_row[8] = {0, 255, 0, 0, 255, 0, 0, 0};
    const std::uint8_t red_row[8] = {0, 0, 255, 0, 0, 255, 0, 0};
    bmp.insert(bmp.end(), green_row, green_row + 8);
    bmp.insert(bmp.end(), red_row, red_row + 8);
    CHECK(bmp.size() == 70);
    const cx::Report bmp_report = cx::analyze_bytes("sample.bmp", bmp);
    CHECK(bmp_report.domain == "image");
    check_measure(bmp_report, "image_width", 2.0, 1e-9, "bmp");
    check_measure(bmp_report, "image_channels", 3.0, 1e-9, "bmp");

    bool image_threw = false;
    try {
        options.domain = cx::Domain::image;
        (void)cx::analyze_bytes("not-an-image", bytes_of("hello"), options);
    } catch (const cx::Error&) {
        image_threw = true;
    }
    CHECK(image_threw);

    const cx::Report python_report =
        cx::analyze_bytes("module.py", bytes_of("def f():\n    return 1\n"));
    CHECK(python_report.domain == "source");
    check_measure(python_report, "source_max_nesting", 1.0, 1e-9, "python");
}

void test_pi_fixture() {
    // 256 decimal digits after the point. This is a fixed analysis fixture,
    // not a randomness test or a claim about the digits of pi.
    const std::string digits =
        "1415926535897932384626433832795028841971693993751058209749445923"
        "0781640628620899862803482534211706798214808651328230664709384460"
        "9550582231725359408128481117450284102701938521105559644622948954"
        "9303819644288109756659334461284756482337867831652712019091456485";
    const std::vector<std::uint8_t> data = bytes_of(digits);
    const cx::Report report = cx::analyze_bytes("pi-256", data);
    CHECK(digits.size() == 256);
    CHECK(report.size_bytes == digits.size());
    CHECK(report.bounds.size() == 7);
    check_measure(report, "byte_entropy", 3.321928, 0.05, "pi");
}

}  // namespace

int main() {
    try {
        test_bit_io();
        test_arithmetic_coder();
        test_models();
        test_lz76();
        test_analysis();
        test_pi_fixture();
        test_adapters();
        test_ncd();
    } catch (const std::exception& error) {
        std::cerr << "UNCAUGHT: " << error.what() << "\n";
        return 1;
    }

    std::cout << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
