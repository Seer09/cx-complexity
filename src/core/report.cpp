#include "cx/cx.hpp"

#include "../models/models.hpp"
#include "adapters.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cx {
namespace {

std::string domain_name(Domain domain) {
    switch (domain) {
    case Domain::automatic:
        return "auto";
    case Domain::bytes:
        return "bytes";
    case Domain::text:
        return "text";
    case Domain::source:
        return "source";
    case Domain::image:
        return "image";
    case Domain::expression:
        return "expression";
    case Domain::time_series:
        return "time-series";
    case Domain::graph:
        return "graph";
    }
    return "bytes";
}

double entropy_from_counts(const std::vector<std::uint64_t>& counts,
                           std::uint64_t total) {
    if (total == 0) {
        return 0.0;
    }
    double bits = 0.0;
    for (std::uint64_t count : counts) {
        if (count == 0) {
            continue;
        }
        const double p = static_cast<double>(count) / static_cast<double>(total);
        bits -= p * std::log2(p);
    }
    return bits;
}

double byte_entropy(std::span<const std::uint8_t> data) {
    std::vector<std::uint64_t> counts(256, 0);
    for (std::uint8_t byte : data) {
        ++counts[byte];
    }
    return entropy_from_counts(counts, static_cast<std::uint64_t>(data.size()));
}

double conditional_entropy_order1(std::span<const std::uint8_t> data) {
    if (data.size() < 2) {
        return 0.0;
    }
    std::vector<std::uint64_t> contexts(256, 0);
    std::unordered_map<std::uint32_t, std::uint64_t> pairs;
    pairs.reserve(data.size());
    for (std::size_t i = 1; i < data.size(); ++i) {
        const std::uint8_t previous = data[i - 1];
        ++contexts[previous];
        ++pairs[(static_cast<std::uint32_t>(previous) << 8) | data[i]];
    }
    std::vector<std::uint64_t> pair_counts;
    pair_counts.reserve(pairs.size());
    for (const auto& [key, count] : pairs) {
        (void)key;
        pair_counts.push_back(count);
    }
    const double joint = entropy_from_counts(pair_counts,
                                             static_cast<std::uint64_t>(data.size() - 1));
    const double marginal = entropy_from_counts(contexts,
                                                static_cast<std::uint64_t>(data.size() - 1));
    return std::max(0.0, joint - marginal);
}

double conditional_entropy_order2(std::span<const std::uint8_t> data) {
    if (data.size() < 3) {
        return 0.0;
    }
    std::unordered_map<std::uint32_t, std::uint64_t> contexts;
    std::unordered_map<std::uint32_t, std::uint64_t> triples;
    contexts.reserve(data.size());
    triples.reserve(data.size());
    for (std::size_t i = 2; i < data.size(); ++i) {
        const std::uint32_t context =
            (static_cast<std::uint32_t>(data[i - 2]) << 8) | data[i - 1];
        const std::uint32_t triple = (context << 8) | data[i];
        ++contexts[context];
        ++triples[triple];
    }
    std::vector<std::uint64_t> triple_counts;
    triple_counts.reserve(triples.size());
    for (const auto& [key, count] : triples) {
        (void)key;
        triple_counts.push_back(count);
    }
    std::vector<std::uint64_t> context_counts;
    context_counts.reserve(contexts.size());
    for (const auto& [key, count] : contexts) {
        (void)key;
        context_counts.push_back(count);
    }
    const double joint = entropy_from_counts(triple_counts,
                                             static_cast<std::uint64_t>(data.size() - 2));
    const double marginal = entropy_from_counts(context_counts,
                                                static_cast<std::uint64_t>(data.size() - 2));
    return std::max(0.0, joint - marginal);
}

std::vector<ScalePoint> build_profile(std::span<const std::uint8_t> data) {
    std::vector<ScalePoint> profile;
    if (data.size() < 32) {
        return profile;
    }

    constexpr std::size_t kMaxProfileBlocks = 65536;
    std::size_t first_scale = 1;
    while ((data.size() + first_scale - 1) / first_scale > kMaxProfileBlocks) {
        first_scale *= 2;
    }

    for (std::size_t scale = first_scale; scale <= data.size() / 32; scale *= 2) {
        const std::size_t block_count = (data.size() + scale - 1) / scale;
        if (block_count < 32) {
            break;
        }

        std::unordered_set<std::string_view> unique_blocks;
        unique_blocks.reserve(std::min<std::size_t>(block_count, kMaxProfileBlocks));
        double entropy_total = 0.0;
        for (std::size_t block = 0; block < block_count; ++block) {
            const std::size_t offset = block * scale;
            const std::size_t length = std::min(scale, data.size() - offset);
            const std::string_view view(
                reinterpret_cast<const char*>(data.data() + offset), length);
            unique_blocks.insert(view);

            std::array<std::uint64_t, 256> counts{};
            for (std::size_t i = 0; i < length; ++i) {
                ++counts[data[offset + i]];
            }
            double block_entropy = 0.0;
            for (std::uint64_t count : counts) {
                if (count != 0) {
                    const double p = static_cast<double>(count) /
                                     static_cast<double>(length);
                    block_entropy -= p * std::log2(p);
                }
            }
            entropy_total += block_entropy;
        }

        ScalePoint point;
        point.scale = static_cast<std::uint64_t>(scale);
        point.blocks = static_cast<std::uint64_t>(block_count);
        point.unique_blocks = static_cast<std::uint64_t>(unique_blocks.size());
        point.bits_per_symbol =
            entropy_total / static_cast<double>(data.size());
        point.reliable = block_count >= 32;
        profile.push_back(point);

        if (scale > data.size() / 64) {
            break;
        }
    }
    return profile;
}

std::string json_escape(std::string_view input) {
    std::ostringstream out;
    for (unsigned char c : input) {
        switch (c) {
        case '"':
            out << "\\\"";
            break;
        case '\\':
            out << "\\\\";
            break;
        case '\b':
            out << "\\b";
            break;
        case '\f':
            out << "\\f";
            break;
        case '\n':
            out << "\\n";
            break;
        case '\r':
            out << "\\r";
            break;
        case '\t':
            out << "\\t";
            break;
        default:
            if (c < 0x20) {
                out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                    << static_cast<unsigned>(c) << std::dec << std::setfill(' ');
            } else {
                out << static_cast<char>(c);
            }
        }
    }
    return out.str();
}

std::string format_double(double value) {
    if (value == 0.0) {
        return "0.0";
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(10) << value;
    return out.str();
}

std::string format_fixed(double value, int precision) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(precision) << value;
    return out.str();
}

std::string xml_escape(std::string_view input) {
    std::ostringstream out;
    for (char c : input) {
        switch (c) {
        case '&':
            out << "&amp;";
            break;
        case '<':
            out << "&lt;";
            break;
        case '>':
            out << "&gt;";
            break;
        case '"':
            out << "&quot;";
            break;
        case '\'':
            out << "&apos;";
            break;
        default:
            out << c;
        }
    }
    return out.str();
}

}  // namespace

Bound bits(const ModelSpec& spec, std::span<const std::uint8_t> data) {
    const detail::EncodedModel encoded = detail::encode_model(spec, data);
    Bound bound;
    bound.model = detail::model_label(spec);
    bound.model_bits = static_cast<std::uint64_t>(encoded.header_bytes) * 8u;
    bound.total_bits = static_cast<std::uint64_t>(encoded.bytes.size()) * 8u;
    bound.data_bits = bound.total_bits - bound.model_bits;
    bound.decode_steps = encoded.decode_steps;
    bound.implicit_model = spec.id != ModelId::stored;
    return bound;
}

double ncd(std::span<const std::uint8_t> a,
           std::span<const std::uint8_t> b,
           const ModelSpec& spec) {
    if (a.empty() || b.empty()) {
        return a.empty() && b.empty() ? 0.0 : 1.0;
    }
    const std::uint64_t ca = bits(spec, a).total_bits;
    const std::uint64_t cb = bits(spec, b).total_bits;
    std::vector<std::uint8_t> joined;
    joined.reserve(a.size() + b.size());
    joined.insert(joined.end(), a.begin(), a.end());
    joined.insert(joined.end(), b.begin(), b.end());
    const std::uint64_t cab = bits(spec, joined).total_bits;
    const std::uint64_t maximum = std::max(ca, cb);
    if (maximum == 0) {
        return 0.0;
    }
    const std::uint64_t minimum = std::min(ca, cb);
    if (cab <= minimum) {
        return 0.0;
    }
    const double value = static_cast<double>(cab - minimum) /
                         static_cast<double>(maximum);
    return std::clamp(value, 0.0, 1.0);
}

Report analyze_bytes(std::string_view name,
                     std::span<const std::uint8_t> data,
                     const AnalyzeOptions& options) {
    if (data.size() > options.max_bytes) {
        throw Error("input exceeds the configured analysis size limit");
    }

    Report report;
    report.name = std::string(name);
    const bool explicit_domain = options.domain != Domain::automatic;
    Domain domain = options.domain;
    if (domain == Domain::automatic) {
        domain = detail::detect_domain(name, data);
    }
    report.domain = domain_name(domain);
    report.size_bytes = data.size();

    std::vector<ModelSpec> specs = {
        ModelSpec{ModelId::stored, 0},
        ModelSpec{ModelId::order_k, 4},
        ModelSpec{ModelId::lzss, 0},
        ModelSpec{ModelId::lz78, 0},
    };
    if (data.size() <= detail::kLz76Limit) {
        specs.push_back(ModelSpec{ModelId::lz76, 0});
    }
    if (data.size() <= detail::kPpmLimit) {
        specs.push_back(ModelSpec{ModelId::ppm, 4});
    }
    if (data.size() <= detail::kMixLimit) {
        specs.push_back(ModelSpec{ModelId::mix, 0});
    }
    for (const ModelSpec& spec : specs) {
        report.bounds.push_back(bits(spec, data));
    }

    const auto best = std::min_element(
        report.bounds.begin(), report.bounds.end(),
        [](const Bound& left, const Bound& right) {
            if (left.total_bits != right.total_bits) {
                return left.total_bits < right.total_bits;
            }
            return left.model_bits < right.model_bits;
        });
    report.best_model = best->model;

    if (!data.empty()) {
        const double size = static_cast<double>(data.size());
        report.measures.push_back({"byte_entropy", "entropy", byte_entropy(data),
                                   "bits/symbol", "estimate", "empirical"});
        report.measures.push_back({"conditional_entropy_1", "entropy",
                                   conditional_entropy_order1(data), "bits/symbol",
                                   "estimate", "empirical"});
        report.measures.push_back({"conditional_entropy_2", "entropy",
                                   conditional_entropy_order2(data), "bits/symbol",
                                   "estimate", "empirical"});
        report.measures.push_back({"best_bits_per_symbol", "mdl",
                                   static_cast<double>(best->total_bits) / size,
                                   "bits/symbol", "upper_bound", best->model});
        report.measures.push_back({"logical_depth_proxy", "depth",
                                   static_cast<double>(best->decode_steps) / size,
                                   "decode operations/symbol", "proxy",
                                   best->model});
        report.measures.push_back({"lz78_phrases", "parsing",
                                   static_cast<double>(detail::lz78_phrase_count(data)),
                                   "phrases", "estimate", "lz78"});
        if (data.size() <= detail::kLz76Limit) {
            report.measures.push_back({"lz76_phrases", "parsing",
                                       static_cast<double>(detail::lz76_phrase_count(data)),
                                       "phrases", "estimate", "lz76"});
        } else {
            report.warnings.push_back(
                "LZ76 coding bound and phrase count skipped above the 1 MiB safety limit.");
        }
        if (data.size() > detail::kPpmLimit) {
            report.warnings.push_back(
                "PPM coding bound skipped above the 1 MiB safety limit.");
        }
        if (data.size() > detail::kMixLimit) {
            report.warnings.push_back(
                "context-mixture coding bound skipped above the 1 MiB safety limit.");
        }
    } else {
        report.warnings.push_back("empty input: only model headers are reported");
    }

    if (options.include_profile) {
        report.profile = build_profile(data);
        if (!report.profile.empty() && report.profile.front().scale > 1) {
            report.warnings.push_back(
                "profile starts at scale " + std::to_string(report.profile.front().scale) +
                " to cap profile work at 65536 blocks");
        }

        if (!data.empty()) {
            const ScalePoint* selected = nullptr;
            double selected_total = std::numeric_limits<double>::infinity();
            double selected_model = 0.0;
            double selected_data = 0.0;
            for (const ScalePoint& point : report.profile) {
                if (!point.reliable || point.blocks < 32) {
                    continue;
                }
                // This is a descriptive two-part segmentation proxy, not a
                // transmitted code. Sixteen bits per block stands in for the
                // cost of selecting and describing one block distribution.
                const double model_bits = static_cast<double>(point.blocks) * 16.0;
                const double data_bits =
                    point.bits_per_symbol * static_cast<double>(data.size());
                const double total = model_bits + data_bits;
                if (total < selected_total) {
                    selected_total = total;
                    selected_model = model_bits;
                    selected_data = data_bits;
                    selected = &point;
                }
            }
            if (selected != nullptr) {
                report.measures.push_back({"effective_complexity_proxy", "mdl",
                                           selected_model, "bits", "proxy",
                                           "profile-block-mdl"});
                report.measures.push_back({"two_part_profile_scale", "mdl",
                                           static_cast<double>(selected->scale),
                                           "bytes", "metadata", "profile-block-mdl"});
                report.measures.push_back({"two_part_profile_blocks", "mdl",
                                           static_cast<double>(selected->blocks),
                                           "blocks", "metadata", "profile-block-mdl"});
                report.measures.push_back({"two_part_profile_data_bits", "mdl",
                                           selected_data, "bits", "estimate",
                                           "profile-block-mdl"});
                report.measures.push_back({"two_part_profile_total_bits", "mdl",
                                           selected_total, "bits", "proxy",
                                           "profile-block-mdl"});
            }
        }
    }

    if (data.size() < 256) {
        report.warnings.push_back(
            "small input: NCD and statistical estimates are unreliable below 256 bytes");
    }
    if (domain != Domain::bytes) {
        report.warnings.push_back(
            "universal bounds and the entropy profile are computed over raw file bytes, not domain tokens, pixels, samples, or graph edges");
    }
    detail::apply_domain_adapter(report, data, domain, explicit_domain);
    return report;
}

Report analyze_file(const std::filesystem::path& path, const AnalyzeOptions& options) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw Error("cannot open input file: " + path.string());
    }
    input.seekg(0, std::ios::end);
    const std::streamoff length = input.tellg();
    if (length < 0) {
        throw Error("cannot determine input file size: " + path.string());
    }
    if (length > static_cast<std::streamoff>(options.max_bytes)) {
        throw Error("input file exceeds the configured analysis size limit");
    }
    input.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(length));
    if (!data.empty()) {
        input.read(reinterpret_cast<char*>(data.data()),
                   static_cast<std::streamsize>(data.size()));
        if (!input) {
            throw Error("failed while reading input file: " + path.string());
        }
    }
    return analyze_bytes(path.filename().string(), data, options);
}

std::string to_json(const Report& report) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"schema\": \"" << kSchema << "\",\n";
    out << "  \"name\": \"" << json_escape(report.name) << "\",\n";
    out << "  \"domain\": \"" << json_escape(report.domain) << "\",\n";
    out << "  \"size_bytes\": " << report.size_bytes << ",\n";
    out << "  \"upper_bound\": " << (report.upper_bound ? "true" : "false") << ",\n";
    out << "  \"best_model\": \"" << json_escape(report.best_model) << "\",\n";
    out << "  \"bounds\": [\n";
    for (std::size_t i = 0; i < report.bounds.size(); ++i) {
        const Bound& bound = report.bounds[i];
        out << "    {\"model\": \"" << json_escape(bound.model)
            << "\", \"model_bits\": " << bound.model_bits
            << ", \"data_bits\": " << bound.data_bits
            << ", \"total_bits\": " << bound.total_bits
            << ", \"decode_steps\": " << bound.decode_steps
            << ", \"implicit_model\": " << (bound.implicit_model ? "true" : "false")
            << "}" << (i + 1 == report.bounds.size() ? "" : ",") << "\n";
    }
    out << "  ],\n";
    out << "  \"measures\": [\n";
    for (std::size_t i = 0; i < report.measures.size(); ++i) {
        const Measure& measure = report.measures[i];
        out << "    {\"id\": \"" << json_escape(measure.id)
            << "\", \"family\": \"" << json_escape(measure.family)
            << "\", \"value\": " << format_double(measure.value)
            << ", \"unit\": \"" << json_escape(measure.unit)
            << "\", \"evidence\": \"" << json_escape(measure.evidence)
            << "\", \"model\": \"" << json_escape(measure.model)
            << "\"}" << (i + 1 == report.measures.size() ? "" : ",") << "\n";
    }
    out << "  ],\n";
    out << "  \"profile\": [\n";
    for (std::size_t i = 0; i < report.profile.size(); ++i) {
        const ScalePoint& point = report.profile[i];
        out << "    {\"scale\": " << point.scale
            << ", \"blocks\": " << point.blocks
            << ", \"unique_blocks\": " << point.unique_blocks
            << ", \"bits_per_symbol\": " << format_double(point.bits_per_symbol)
            << ", \"reliable\": " << (point.reliable ? "true" : "false")
            << "}" << (i + 1 == report.profile.size() ? "" : ",") << "\n";
    }
    out << "  ],\n";
    out << "  \"warnings\": [";
    for (std::size_t i = 0; i < report.warnings.size(); ++i) {
        out << (i == 0 ? "" : ", ") << "\"" << json_escape(report.warnings[i]) << "\"";
    }
    out << "]\n";
    out << "}\n";
    return out.str();
}

std::string to_text(const Report& report) {
    std::ostringstream out;
    out << "cx report: " << report.name << "\n";
    out << "domain: " << report.domain << "   size: " << report.size_bytes << " bytes\n";
    out << "all coding bounds are self-describing upper bounds\n\n";

    if (!report.bounds.empty()) {
        const auto best = std::find_if(report.bounds.begin(), report.bounds.end(),
                                       [&](const Bound& bound) {
                                           return bound.model == report.best_model;
                                       });
        if (best != report.bounds.end()) {
            const double bps = report.size_bytes == 0
                                   ? 0.0
                                   : static_cast<double>(best->total_bits) /
                                         static_cast<double>(report.size_bytes);
            out << "best upper bound: " << best->model << "  "
                << best->total_bits << " bits  (" << format_fixed(bps, 3)
                << " bits/symbol)\n\n";
        }
    }

    out << "bounds:\n";
    for (const Bound& bound : report.bounds) {
        out << "  " << std::left << std::setw(12) << bound.model << std::right
            << std::setw(12) << bound.total_bits << " bits   model "
            << std::setw(8) << bound.model_bits << " + data " << std::setw(10)
            << bound.data_bits;
        if (bound.implicit_model) {
            out << "   [implicit model]";
        }
        out << "\n";
    }

    out << "\nmeasures:\n";
    for (const Measure& measure : report.measures) {
        out << "  " << std::left << std::setw(24) << measure.id << std::right
            << std::setw(12) << format_fixed(measure.value, 3) << " "
            << measure.unit << "   [" << measure.evidence << "]\n";
    }

    if (!report.profile.empty()) {
        out << "\nprofile (block entropy, bits per original symbol):\n";
        for (const ScalePoint& point : report.profile) {
            out << "  scale " << std::setw(7) << point.scale << "  "
                << format_fixed(point.bits_per_symbol, 3) << "  blocks "
                << point.blocks << "  unique " << point.unique_blocks << "\n";
        }
    }

    if (!report.warnings.empty()) {
        out << "\nwarnings:\n";
        for (const std::string& warning : report.warnings) {
            out << "  - " << warning << "\n";
        }
    }
    return out.str();
}

std::string to_svg(const Report& report) {
    constexpr double width = 720.0;
    const double bounds_height = 40.0 + static_cast<double>(report.bounds.size()) * 28.0;
    const double profile_height = report.profile.empty() ? 0.0 : 230.0;
    const double height = 70.0 + bounds_height + profile_height + 30.0;
    const double chart_left = 175.0;
    const double chart_width = 500.0;

    std::uint64_t max_bits = 1;
    for (const Bound& bound : report.bounds) {
        max_bits = std::max(max_bits, bound.total_bits);
    }

    std::ostringstream out;
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << format_fixed(width, 0)
        << "\" height=\"" << format_fixed(height, 0)
        << "\" viewBox=\"0 0 " << format_fixed(width, 0) << " "
        << format_fixed(height, 0) << "\">\n";
    out << "<rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/>\n";
    out << "<style>text{font-family:Segoe UI,Arial,sans-serif;fill:#202124}"
           ".small{font-size:11px}.label{font-size:12px}.title{font-size:18px;font-weight:600}"
           ".axis{stroke:#9aa0a6;stroke-width:1}.bar{fill:#4285f4}.curve{fill:none;stroke:#d93025;stroke-width:2}</style>\n";
    out << "<text x=\"20\" y=\"30\" class=\"title\">cx complexity report: "
        << xml_escape(report.name) << "</text>\n";
    out << "<text x=\"20\" y=\"50\" class=\"small\">" << xml_escape(report.domain)
        << " / " << report.size_bytes
        << " bytes / all coding bounds are upper bounds</text>\n";

    double y = 75.0;
    for (const Bound& bound : report.bounds) {
        const double bar_width =
            chart_width * static_cast<double>(bound.total_bits) /
            static_cast<double>(max_bits);
        out << "<text x=\"20\" y=\"" << format_fixed(y + 12.0, 1)
            << "\" class=\"label\">" << xml_escape(bound.model) << "</text>\n";
        out << "<rect x=\"" << format_fixed(chart_left, 1) << "\" y=\""
            << format_fixed(y, 1) << "\" width=\"" << format_fixed(bar_width, 1)
            << "\" height=\"16\" rx=\"3\" class=\"bar\"/>\n";
        out << "<text x=\"" << format_fixed(chart_left + bar_width + 8.0, 1)
            << "\" y=\"" << format_fixed(y + 12.0, 1) << "\" class=\"small\">"
            << bound.total_bits << " bits</text>\n";
        y += 28.0;
    }

    if (!report.profile.empty()) {
        const double top = y + 30.0;
        const double left = 70.0;
        const double width_plot = 610.0;
        const double height_plot = 150.0;
        const double bottom = top + height_plot;
        double max_rate = 0.0;
        for (const ScalePoint& point : report.profile) {
            max_rate = std::max(max_rate, point.bits_per_symbol);
        }
        if (max_rate <= 0.0) {
            max_rate = 1.0;
        }
        out << "<text x=\"20\" y=\"" << format_fixed(top - 10.0, 1)
            << "\" class=\"title\">multi-scale profile</text>\n";
        out << "<line x1=\"" << format_fixed(left, 1) << "\" y1=\""
            << format_fixed(bottom, 1) << "\" x2=\"" << format_fixed(left + width_plot, 1)
            << "\" y2=\"" << format_fixed(bottom, 1) << "\" class=\"axis\"/>\n";
        out << "<line x1=\"" << format_fixed(left, 1) << "\" y1=\""
            << format_fixed(top, 1) << "\" x2=\"" << format_fixed(left, 1)
            << "\" y2=\"" << format_fixed(bottom, 1) << "\" class=\"axis\"/>\n";
        out << "<text x=\"20\" y=\"" << format_fixed(top + 10.0, 1)
            << "\" class=\"small\">bits/symbol</text>\n";
        out << "<text x=\"" << format_fixed(left - 20.0, 1) << "\" y=\""
            << format_fixed(top + height_plot / 2.0, 1)
            << "\" class=\"small\" transform=\"rotate(-90 " << format_fixed(left - 20.0, 1)
            << " " << format_fixed(top + height_plot / 2.0, 1)
            << ")\">H(s)/s</text>\n";
        out << "<text x=\"" << format_fixed(left, 1) << "\" y=\""
            << format_fixed(bottom + 18.0, 1) << "\" class=\"small\">scale 1</text>\n";
        out << "<text x=\"" << format_fixed(left + width_plot - 90.0, 1) << "\" y=\""
            << format_fixed(bottom + 18.0, 1) << "\" class=\"small\">scale "
            << report.profile.back().scale << "</text>\n";

        const double log_max = std::log2(static_cast<double>(report.profile.back().scale));
        out << "<polyline class=\"curve\" points=\"";
        for (const ScalePoint& point : report.profile) {
            const double log_scale = std::log2(static_cast<double>(point.scale));
            const double px = left + (log_max == 0.0 ? 0.0 : (log_scale / log_max) * width_plot);
            const double py = bottom -
                              (point.bits_per_symbol / max_rate) * height_plot;
            out << format_fixed(px, 1) << "," << format_fixed(py, 1) << " ";
        }
        out << "\"/>\n";
    }

    out << "</svg>\n";
    return out.str();
}

}  // namespace cx
