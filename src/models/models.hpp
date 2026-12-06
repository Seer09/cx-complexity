#pragma once

#include "cx/cx.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace cx::detail {

struct EncodedModel {
    std::vector<std::uint8_t> bytes;
    std::size_t header_bytes = 0;
    std::uint64_t decode_steps = 0;
};

struct DecodedModel {
    std::vector<std::uint8_t> data;
    std::uint64_t decode_steps = 0;
};

inline constexpr std::uint64_t kLz76Limit = 1ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kPpmLimit = 1ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kMixLimit = 1ull * 1024ull * 1024ull;

EncodedModel encode_model(const ModelSpec& spec, std::span<const std::uint8_t> data);
DecodedModel decode_model(std::span<const std::uint8_t> encoded);
std::string model_label(const ModelSpec& spec);
std::uint64_t lz78_phrase_count(std::span<const std::uint8_t> data);
std::uint64_t lz76_phrase_count(std::span<const std::uint8_t> data);

}  // namespace cx::detail
