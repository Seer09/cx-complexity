#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cx {

inline constexpr std::string_view kVersion = "0.1.0";
inline constexpr std::string_view kSchema = "cx.report.v1";

enum class Domain {
    automatic,
    bytes,
    text,
    source,
    image,
    expression,
    time_series,  // Explicit selection: numeric text in input order.
    graph         // Explicit selection: one undirected edge per line.
};

// LZ76, PPM, and mix have a 1 MiB analysis cap because their state grows
// with the input. LZSS and LZ78 have no model-specific cap below 512 MiB.
enum class ModelId { stored, order_k, lzss, lz78, lz76, ppm, mix };

struct ModelSpec {
    ModelId id = ModelId::order_k;
    // order_k uses 0..8 and ppm uses 0..6. Other models ignore this field.
    unsigned order = 4;
};

// One self-describing encoding of the input under a named model.
// total_bits is an upper bound within that model class, not an approximation
// to universal Kolmogorov complexity.
struct Bound {
    std::string model;
    std::uint64_t model_bits = 0;
    std::uint64_t data_bits = 0;
    std::uint64_t total_bits = 0;
    std::uint64_t decode_steps = 0;
    bool implicit_model = false;
};

struct Measure {
    std::string id;
    std::string family;
    double value = 0.0;
    std::string unit;
    std::string evidence;
    std::string model;
};

struct ScalePoint {
    std::uint64_t scale = 1;
    std::uint64_t blocks = 0;
    std::uint64_t unique_blocks = 0;
    double bits_per_symbol = 0.0;
    bool reliable = true;
};

struct AnalyzeOptions {
    Domain domain = Domain::automatic;
    bool include_profile = true;
    std::size_t max_bytes = 16u * 1024u * 1024u;
};

struct Report {
    std::string name;
    std::string domain;
    std::uint64_t size_bytes = 0;
    std::vector<Bound> bounds;
    std::string best_model;
    std::vector<Measure> measures;
    std::vector<ScalePoint> profile;
    std::vector<std::string> warnings;
    bool upper_bound = true;
};

class Error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Encode data under spec and return its self-describing code length.
// Throws Error for an invalid order or an oversized input.
Bound bits(const ModelSpec& spec, std::span<const std::uint8_t> data);

// Normalized compression distance under one fixed compressor. Headers are
// included in all three lengths. Both empty inputs return 0; exactly one
// empty input returns 1.
double ncd(std::span<const std::uint8_t> a,
           std::span<const std::uint8_t> b,
           const ModelSpec& spec = {ModelId::lzss, 0});

// Add bounds, measures, and an optional entropy profile. Domain adapters
// add descriptive measures; they do not replace the raw-byte bounds.
Report analyze_bytes(std::string_view name,
                     std::span<const std::uint8_t> data,
                     const AnalyzeOptions& options = {});
Report analyze_file(const std::filesystem::path& path,
                    const AnalyzeOptions& options = {});

// Deterministic renderers. JSON uses schema cx.report.v1.
std::string to_json(const Report& report);
std::string to_text(const Report& report);
std::string to_svg(const Report& report);

}  // namespace cx
