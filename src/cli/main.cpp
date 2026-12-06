#include "cx/cx.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

struct CliOptions {
    cx::Domain domain = cx::Domain::automatic;
    bool json = false;
    bool profile = true;
    bool help = false;
    bool version = false;
    std::filesystem::path input;
    std::filesystem::path svg;
};

std::string json_string(std::string_view input) {
    std::ostringstream out;
    for (unsigned char c : input) {
        switch (c) {
        case '"':
            out << "\\\"";
            break;
        case '\\':
            out << "\\\\";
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

bool parse_domain(std::string_view text, cx::Domain& domain) {
    if (text == "auto") {
        domain = cx::Domain::automatic;
    } else if (text == "bytes") {
        domain = cx::Domain::bytes;
    } else if (text == "text") {
        domain = cx::Domain::text;
    } else if (text == "source") {
        domain = cx::Domain::source;
    } else if (text == "image") {
        domain = cx::Domain::image;
    } else if (text == "expr" || text == "expression") {
        domain = cx::Domain::expression;
    } else if (text == "series" || text == "timeseries" ||
               text == "time-series") {
        domain = cx::Domain::time_series;
    } else if (text == "graph" || text == "edges") {
        domain = cx::Domain::graph;
    } else {
        return false;
    }
    return true;
}

void usage(std::ostream& out) {
    out << "cx complexity profiler\n\n"
        << "usage:\n"
        << "  cx analyze <file|-> [--domain auto|bytes|text|source|image|expr|series|graph]\n"
        << "                       [--profile] [--no-profile] [--json] [--svg <path>]\n"
        << "  cx ncd <a> <b> [--json]\n"
        << "  cx --help\n"
        << "  cx --version\n\n"
        << "Every coding bound is a self-describing upper bound from a named model.\n";
}

std::vector<std::uint8_t> read_stream(std::istream& input, std::size_t maximum) {
    std::vector<std::uint8_t> data;
    data.reserve(std::min<std::size_t>(maximum, 1u << 20));
    char buffer[64 * 1024];
    while (input) {
        input.read(buffer, sizeof(buffer));
        const std::streamsize got = input.gcount();
        if (got <= 0) {
            break;
        }
        if (data.size() + static_cast<std::size_t>(got) > maximum) {
            throw cx::Error("input exceeds the configured analysis size limit");
        }
        data.insert(data.end(), buffer, buffer + got);
    }
    if (input.bad()) {
        throw cx::Error("failed while reading input");
    }
    return data;
}

std::vector<std::uint8_t> read_file(const std::filesystem::path& path,
                                    std::size_t maximum) {
    if (path == "-") {
#ifdef _WIN32
        if (_setmode(_fileno(stdin), _O_BINARY) == -1) {
            throw cx::Error("failed to switch stdin to binary mode");
        }
#endif
        return read_stream(std::cin, maximum);
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw cx::Error("cannot open input file: " + path.string());
    }
    return read_stream(input, maximum);
}

std::string read_name(const std::filesystem::path& path) {
    if (path == "-") {
        return "stdin";
    }
    return path.filename().string();
}

int run_analyze(const CliOptions& options) {
    const std::uint64_t limit = 16ull * 1024ull * 1024ull;
    cx::AnalyzeOptions analysis;
    analysis.domain = options.domain;
    analysis.include_profile = options.profile;
    analysis.max_bytes = static_cast<std::size_t>(limit);

    std::vector<std::uint8_t> data = read_file(options.input, analysis.max_bytes);
    const cx::Report report =
        cx::analyze_bytes(read_name(options.input), data, analysis);

    if (!options.svg.empty()) {
        std::ofstream svg(options.svg, std::ios::binary);
        if (!svg) {
            throw cx::Error("cannot write SVG file: " + options.svg.string());
        }
        svg << cx::to_svg(report);
        if (!svg) {
            throw cx::Error("failed while writing SVG file: " + options.svg.string());
        }
    }

    if (options.json) {
        std::cout << cx::to_json(report);
    } else {
        std::cout << cx::to_text(report);
        if (!options.svg.empty()) {
            std::cout << "\nwrote SVG: " << options.svg.string() << "\n";
        }
    }
    return 0;
}

int run_ncd(const std::filesystem::path& a_path,
            const std::filesystem::path& b_path,
            bool json) {
    constexpr std::size_t limit = 16u * 1024u * 1024u;
    const std::vector<std::uint8_t> a = read_file(a_path, limit);
    const std::vector<std::uint8_t> b = read_file(b_path, limit);
    const cx::ModelSpec spec{cx::ModelId::lzss, 0};
    const cx::Bound ca = cx::bits(spec, a);
    const cx::Bound cb = cx::bits(spec, b);
    std::vector<std::uint8_t> joined;
    joined.reserve(a.size() + b.size());
    joined.insert(joined.end(), a.begin(), a.end());
    joined.insert(joined.end(), b.begin(), b.end());
    const cx::Bound cab = cx::bits(spec, joined);
    double value = 0.0;
    if (a.empty() || b.empty()) {
        value = (a.empty() && b.empty()) ? 0.0 : 1.0;
    } else {
        const std::uint64_t minimum = std::min(ca.total_bits, cb.total_bits);
        const std::uint64_t maximum = std::max(ca.total_bits, cb.total_bits);
        value = maximum == 0
                    ? 0.0
                    : std::clamp((static_cast<double>(cab.total_bits) -
                                  static_cast<double>(minimum)) /
                                     static_cast<double>(maximum),
                                 0.0, 1.0);
    }

    if (json) {
        std::cout << "{\"schema\":\"cx.ncd.v1\","
                  << "\"a\":\"" << json_string(a_path.string()) << "\","
                  << "\"b\":\"" << json_string(b_path.string()) << "\","
                  << "\"model\":\"lzss\","
                  << "\"compressed_bits_a\":" << ca.total_bits << ","
                  << "\"compressed_bits_b\":" << cb.total_bits << ","
                  << "\"compressed_bits_ab\":" << cab.total_bits << ","
                  << "\"ncd\":" << std::setprecision(10) << value << "}\n";
    } else {
        std::cout << "cx ncd (fixed LZSS compressor)\n"
                  << "  a:  " << a_path.string() << "  " << ca.total_bits << " bits\n"
                  << "  b:  " << b_path.string() << "  " << cb.total_bits << " bits\n"
                  << "  ab: " << cab.total_bits << " bits\n"
                  << "  NCD: " << std::setprecision(10) << value << "\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            usage(std::cerr);
            return 2;
        }

        const std::string_view command(argv[1]);
        if (command == "--help" || command == "-h" || command == "help") {
            usage(std::cout);
            return 0;
        }
        if (command == "--version") {
            std::cout << "cx " << cx::kVersion << "\n";
            return 0;
        }

        if (command == "analyze") {
            CliOptions options;
            for (int i = 2; i < argc; ++i) {
                const std::string_view argument(argv[i]);
                if (argument == "--json") {
                    options.json = true;
                } else if (argument == "--profile") {
                    options.profile = true;
                } else if (argument == "--no-profile") {
                    options.profile = false;
                } else if (argument == "--domain") {
                    if (++i >= argc ||
                        !parse_domain(argv[i], options.domain)) {
                        std::cerr << "cx: invalid or missing --domain value\n";
                        return 2;
                    }
                } else if (argument == "--svg") {
                    if (++i >= argc) {
                        std::cerr << "cx: --svg requires a path\n";
                        return 2;
                    }
                    options.svg = argv[i];
                } else if (argument == "--help" || argument == "-h") {
                    usage(std::cout);
                    return 0;
                } else if (argument == "-") {
                    if (options.input.empty()) {
                        options.input = argv[i];
                    } else {
                        std::cerr << "cx: analyze accepts exactly one input\n";
                        return 2;
                    }
                } else if (!argument.empty() && argument.front() == '-') {
                    std::cerr << "cx: unknown option " << argument << "\n";
                    return 2;
                } else if (options.input.empty()) {
                    options.input = argv[i];
                } else {
                    std::cerr << "cx: analyze accepts exactly one input\n";
                    return 2;
                }
            }
            if (options.input.empty()) {
                std::cerr << "cx: analyze requires an input file or '-'\n";
                return 2;
            }
            return run_analyze(options);
        }

        if (command == "ncd") {
            std::vector<std::filesystem::path> inputs;
            bool json = false;
            for (int i = 2; i < argc; ++i) {
                const std::string_view argument(argv[i]);
                if (argument == "--json") {
                    json = true;
                } else if (argument == "--help" || argument == "-h") {
                    usage(std::cout);
                    return 0;
                } else if (argument == "-") {
                    inputs.emplace_back(argv[i]);
                } else if (!argument.empty() && argument.front() == '-') {
                    std::cerr << "cx: unknown option " << argument << "\n";
                    return 2;
                } else {
                    inputs.emplace_back(argv[i]);
                }
            }
            if (inputs.size() != 2) {
                std::cerr << "cx: ncd requires exactly two input files\n";
                return 2;
            }
            return run_ncd(inputs[0], inputs[1], json);
        }

        std::cerr << "cx: unknown command " << command << "\n";
        usage(std::cerr);
        return 2;
    } catch (const cx::Error& error) {
        std::cerr << "cx: " << error.what() << "\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "cx: unexpected failure: " << error.what() << "\n";
        return 1;
    }
}
