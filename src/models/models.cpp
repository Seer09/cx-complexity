#include "models.hpp"

#include "../core/bitio.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cx::detail {
namespace {

constexpr std::uint8_t kMagic0 = static_cast<std::uint8_t>('C');
constexpr std::uint8_t kMagic1 = static_cast<std::uint8_t>('X');
constexpr std::uint8_t kFormatVersion = 1;
constexpr std::size_t kHeaderBytes = 13;
constexpr std::uint64_t kMaxDecodedBytes = 512ull * 1024ull * 1024ull;

std::uint8_t id_code(ModelId id) {
    return static_cast<std::uint8_t>(id);
}

ModelId id_from_code(std::uint8_t code) {
    switch (code) {
    case 0:
        return ModelId::stored;
    case 1:
        return ModelId::order_k;
    case 2:
        return ModelId::lzss;
    case 3:
        return ModelId::lz78;
    case 4:
        return ModelId::lz76;
    case 5:
        return ModelId::ppm;
    case 6:
        return ModelId::mix;
    default:
        throw Error("unknown model identifier in stream header");
    }
}

std::vector<std::uint8_t> make_header(ModelId id, unsigned config, std::uint64_t size) {
    if (size > kMaxDecodedBytes) {
        throw Error("input exceeds the model's 512 MiB safety limit");
    }
    std::vector<std::uint8_t> header(kHeaderBytes, 0);
    header[0] = kMagic0;
    header[1] = kMagic1;
    header[2] = kFormatVersion;
    header[3] = id_code(id);
    header[4] = static_cast<std::uint8_t>(config);
    for (unsigned i = 0; i < 8; ++i) {
        header[5 + i] = static_cast<std::uint8_t>((size >> (8 * i)) & 0xFFu);
    }
    return header;
}

struct ParsedHeader {
    ModelId id = ModelId::stored;
    unsigned config = 0;
    std::uint64_t size = 0;
    std::span<const std::uint8_t> payload;
};

ParsedHeader parse_header(std::span<const std::uint8_t> encoded) {
    if (encoded.size() < kHeaderBytes) {
        throw Error("truncated model header");
    }
    if (encoded[0] != kMagic0 || encoded[1] != kMagic1 || encoded[2] != kFormatVersion) {
        throw Error("invalid model stream header");
    }

    ParsedHeader header;
    header.id = id_from_code(encoded[3]);
    header.config = encoded[4];
    for (unsigned i = 0; i < 8; ++i) {
        header.size |= static_cast<std::uint64_t>(encoded[5 + i]) << (8 * i);
    }
    if (header.size > kMaxDecodedBytes) {
        throw Error("model stream declares an oversized output");
    }
    header.payload = encoded.subspan(kHeaderBytes);
    return header;
}

void append_bytes(std::vector<std::uint8_t>& target,
                  const std::vector<std::uint8_t>& header,
                  const std::vector<std::uint8_t>& payload) {
    target.reserve(header.size() + payload.size());
    target.insert(target.end(), header.begin(), header.end());
    target.insert(target.end(), payload.begin(), payload.end());
}

class OrderKBitModel {
public:
    explicit OrderKBitModel(unsigned order) : order_(order), table_(kTableSize) {
        if (order > 8) {
            throw Error("order-k context order must be between 0 and 8");
        }
        mask_ = order == 0 ? 0ull : (order == 8 ? ~0ull : ((1ull << (order * 8)) - 1ull));
    }

    std::uint32_t probability_zero() {
        const std::uint64_t h = mix(history_ ^ (static_cast<std::uint64_t>(prefix_) << 48));
        const std::uint64_t tag = h | 1ull;
        Entry& candidate = table_[h & (kTableSize - 1)];
        if (candidate.tag != tag) {
            candidate.tag = tag;
            candidate.c0 = 1;
            candidate.c1 = 1;
        }
        current_ = &candidate;
        const std::uint32_t total = candidate.c0 + candidate.c1;
        std::uint32_t p0 = static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(candidate.c0) * kTotal + total / 2) / total);
        if (p0 == 0) {
            p0 = 1;
        }
        if (p0 >= kTotal) {
            p0 = kTotal - 1;
        }
        return p0;
    }

    void update(unsigned bit) {
        if (current_ == nullptr) {
            throw Error("order-k model update before prediction");
        }
        if (bit == 0) {
            ++current_->c0;
        } else {
            ++current_->c1;
        }
        if (current_->c0 + current_->c1 >= 4096) {
            current_->c0 = std::max<std::uint32_t>(1, current_->c0 / 2);
            current_->c1 = std::max<std::uint32_t>(1, current_->c1 / 2);
        }

        prefix_ = (prefix_ << 1) | bit;
        if (prefix_ >= 256) {
            const std::uint8_t byte = static_cast<std::uint8_t>(prefix_ & 0xFFu);
            history_ = ((history_ << 8) | byte) & mask_;
            prefix_ = 1;
        }
    }

private:
    static constexpr std::uint32_t kTotal = 4096;
    static constexpr std::size_t kTableSize = 1u << 20;

    struct Entry {
        std::uint64_t tag = 0;
        std::uint32_t c0 = 1;
        std::uint32_t c1 = 1;
    };

    static std::uint64_t mix(std::uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    }

    unsigned order_ = 0;
    std::uint64_t history_ = 0;
    std::uint64_t mask_ = 0;
    std::uint32_t prefix_ = 1;
    Entry* current_ = nullptr;
    std::vector<Entry> table_;
};

std::vector<std::uint8_t> encode_order_k(std::span<const std::uint8_t> data,
                                         unsigned order,
                                         std::uint64_t& steps) {
    OrderKBitModel model(order);
    ArithmeticEncoder encoder;
    for (std::uint8_t byte : data) {
        for (int shift = 7; shift >= 0; --shift) {
            const unsigned bit = (byte >> shift) & 1u;
            const std::uint32_t p0 = model.probability_zero();
            encoder.encode(bit == 0 ? 0u : p0,
                           bit == 0 ? p0 : 4096u,
                           4096u);
            model.update(bit);
            ++steps;
        }
    }
    return encoder.finish();
}

std::vector<std::uint8_t> decode_order_k(std::span<const std::uint8_t> payload,
                                         std::uint64_t size,
                                         unsigned order,
                                         std::uint64_t& steps) {
    if (size > 0 && payload.empty()) {
        throw Error("empty order-k payload");
    }
    OrderKBitModel model(order);
    ArithmeticDecoder decoder(payload);
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(size));
    for (std::uint64_t i = 0; i < size; ++i) {
        std::uint8_t byte = 0;
        for (unsigned bit_index = 0; bit_index < 8; ++bit_index) {
            const std::uint32_t p0 = model.probability_zero();
            const std::uint32_t target = decoder.target(4096u);
            const unsigned bit = target >= p0 ? 1u : 0u;
            decoder.decode(bit == 0 ? 0u : p0,
                           bit == 0 ? p0 : 4096u,
                           4096u);
            model.update(bit);
            byte = static_cast<std::uint8_t>((byte << 1) | bit);
            ++steps;
        }
        output.push_back(byte);
    }
    return output;
}

struct LzssToken {
    bool literal = true;
    std::uint8_t value = 0;
    std::uint16_t distance = 0;
    std::uint32_t length = 1;
};

std::uint32_t hash3(std::span<const std::uint8_t> data, std::size_t pos) {
    const std::uint32_t a = data[pos];
    const std::uint32_t b = data[pos + 1];
    const std::uint32_t c = data[pos + 2];
    return ((a * 251u + b) * 251u + c) & 0xFFFFu;
}

std::vector<std::uint8_t> encode_lzss(std::span<const std::uint8_t> data,
                                      std::uint64_t& steps) {
    const std::size_t n = data.size();
    if (n > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
        throw Error("input is too large for the LZSS parser");
    }

    std::vector<std::int32_t> head(1u << 16, -1);
    std::vector<std::int32_t> previous(n, -1);
    std::vector<LzssToken> tokens;
    tokens.reserve(n / 2 + 1);

    auto insert_position = [&](std::size_t pos) {
        if (pos + 2 >= n) {
            return;
        }
        const std::uint32_t h = hash3(data, pos);
        previous[pos] = head[h];
        head[h] = static_cast<std::int32_t>(pos);
    };

    std::size_t pos = 0;
    while (pos < n) {
        std::size_t best_length = 0;
        std::size_t best_distance = 0;
        if (pos + 2 < n) {
            const std::uint32_t h = hash3(data, pos);
            std::int32_t candidate = head[h];
            unsigned chain = 0;
            while (candidate >= 0 && chain < 128) {
                const std::size_t c = static_cast<std::size_t>(candidate);
                if (pos - c > 4096) {
                    break;
                }
                const std::size_t limit = std::min<std::size_t>(4098, n - pos);
                std::size_t length = 0;
                while (length < limit && data[c + length] == data[pos + length]) {
                    ++length;
                }
                if (length > best_length) {
                    best_length = length;
                    best_distance = pos - c;
                }
                if (best_length == limit) {
                    break;
                }
                candidate = previous[c];
                ++chain;
            }
        }

        LzssToken token;
        if (best_length >= 4) {
            token.literal = false;
            token.distance = static_cast<std::uint16_t>(best_distance);
            token.length = static_cast<std::uint32_t>(best_length);
        } else {
            token.literal = true;
            token.value = data[pos];
            best_length = 1;
        }
        tokens.push_back(token);
        for (std::size_t i = 0; i < best_length; ++i) {
            insert_position(pos + i);
        }
        pos += best_length;
        ++steps;
    }

    BitWriter writer;
    for (std::size_t group = 0; group < tokens.size(); group += 8) {
        for (std::size_t i = 0; i < 8; ++i) {
            const bool literal = group + i < tokens.size() && tokens[group + i].literal;
            writer.put(literal ? 1u : 0u);
        }
        for (std::size_t i = 0; i < 8 && group + i < tokens.size(); ++i) {
            const LzssToken& token = tokens[group + i];
            if (token.literal) {
                writer.put_bits(token.value, 8);
            } else {
                writer.put_bits(static_cast<std::uint64_t>(token.distance - 1), 12);
                writer.put_bits(static_cast<std::uint64_t>(token.length - 3), 12);
                steps += token.length;
            }
        }
    }
    return writer.take();
}

std::vector<std::uint8_t> decode_lzss(std::span<const std::uint8_t> payload,
                                      std::uint64_t size,
                                      std::uint64_t& steps) {
    BitReader reader(payload);
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(size));
    while (output.size() < size) {
        const std::uint32_t flags = static_cast<std::uint32_t>(reader.get_bits(8));
        for (unsigned i = 0; i < 8 && output.size() < size; ++i) {
            if ((flags >> (7 - i)) & 1u) {
                if (reader.past_end()) {
                    throw Error("truncated LZSS literal");
                }
                output.push_back(static_cast<std::uint8_t>(reader.get_bits(8)));
                ++steps;
            } else {
                if (reader.past_end()) {
                    throw Error("truncated LZSS match");
                }
                const std::size_t distance = static_cast<std::size_t>(reader.get_bits(12) + 1);
                const std::size_t length = static_cast<std::size_t>(reader.get_bits(12) + 3);
                if (distance > output.size() || output.size() + length > size) {
                    throw Error("invalid LZSS back-reference");
                }
                for (std::size_t j = 0; j < length; ++j) {
                    output.push_back(output[output.size() - distance]);
                    ++steps;
                }
            }
        }
    }
    return output;
}

struct Lz78Pair {
    std::uint32_t parent = 0;
    std::uint16_t symbol = 0;
};

std::vector<Lz78Pair> parse_lz78(std::span<const std::uint8_t> data) {
    std::vector<Lz78Pair> pairs;
    if (data.empty()) {
        return pairs;
    }

    std::unordered_map<std::uint64_t, std::uint32_t> transitions;
    transitions.reserve(std::min<std::size_t>(data.size(), 1u << 20));
    std::uint32_t next_node = 1;
    std::size_t pos = 0;
    while (pos < data.size()) {
        std::uint32_t node = 0;
        std::size_t cursor = pos;
        while (cursor < data.size()) {
            const std::uint64_t key =
                (static_cast<std::uint64_t>(node) << 8) | data[cursor];
            const auto found = transitions.find(key);
            if (found == transitions.end()) {
                break;
            }
            node = found->second;
            ++cursor;
        }

        if (cursor < data.size()) {
            const std::uint8_t symbol = data[cursor];
            const std::uint64_t key =
                (static_cast<std::uint64_t>(node) << 8) | symbol;
            transitions.emplace(key, next_node++);
            pairs.push_back({node, symbol});
            pos = cursor + 1;
        } else {
            pairs.push_back({node, 256});
            break;
        }
    }
    return pairs;
}

void put_gamma(BitWriter& writer, std::uint64_t value) {
    if (value == 0) {
        throw Error("gamma code cannot represent zero");
    }
    unsigned highest = 0;
    for (unsigned i = 0; i < 64; ++i) {
        if ((value >> i) & 1ull) {
            highest = i;
        }
    }
    for (unsigned i = 0; i < highest; ++i) {
        writer.put(0);
    }
    writer.put_bits(value, highest + 1);
}

std::uint64_t get_gamma(BitReader& reader) {
    unsigned zeros = 0;
    while (reader.get() == 0) {
        ++zeros;
        if (zeros > 48) {
            throw Error("invalid gamma code in model stream");
        }
        if (reader.past_end()) {
            throw Error("truncated gamma code in model stream");
        }
    }
    std::uint64_t value = 1;
    for (unsigned i = 0; i < zeros; ++i) {
        value = (value << 1) | reader.get();
    }
    return value;
}

std::vector<std::uint8_t> encode_lz78(std::span<const std::uint8_t> data,
                                      std::uint64_t& steps) {
    const std::vector<Lz78Pair> pairs = parse_lz78(data);
    BitWriter writer;
    for (const Lz78Pair& pair : pairs) {
        put_gamma(writer, static_cast<std::uint64_t>(pair.parent) + 1);
        writer.put_bits(pair.symbol, 9);
        ++steps;
    }
    steps += data.size();
    return writer.take();
}

std::vector<std::uint8_t> decode_lz78(std::span<const std::uint8_t> payload,
                                      std::uint64_t size,
                                      std::uint64_t& steps) {
    if (size > 0 && payload.empty()) {
        throw Error("empty LZ78 payload");
    }

    struct Entry {
        std::uint32_t parent = 0;
        std::uint16_t symbol = 0;
    };

    std::vector<Entry> dictionary;
    dictionary.push_back({0, 0});
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(size));

    BitReader reader(payload);
    while (output.size() < size) {
        if (reader.past_end()) {
            throw Error("truncated LZ78 pair");
        }
        const std::uint64_t encoded_index = get_gamma(reader);
        if (encoded_index == 0) {
            throw Error("invalid LZ78 dictionary index");
        }
        const std::uint64_t index64 = encoded_index - 1;
        if (index64 >= dictionary.size()) {
            throw Error("LZ78 dictionary index out of range");
        }
        const std::uint16_t symbol = static_cast<std::uint16_t>(reader.get_bits(9));

        std::vector<std::uint8_t> phrase;
        for (std::uint64_t node = index64; node != 0; node = dictionary[node].parent) {
            if (node >= dictionary.size()) {
                throw Error("corrupt LZ78 dictionary chain");
            }
            phrase.push_back(static_cast<std::uint8_t>(dictionary[node].symbol));
        }
        std::reverse(phrase.begin(), phrase.end());

        for (std::uint8_t value : phrase) {
            if (output.size() >= size) {
                throw Error("LZ78 phrase exceeds declared output size");
            }
            output.push_back(value);
        }

        if (symbol == 256) {
            if (output.size() != size) {
                throw Error("LZ78 end marker before declared output size");
            }
            ++steps;
            break;
        }

        if (symbol > 255) {
            throw Error("invalid LZ78 symbol");
        }
        if (output.size() >= size) {
            throw Error("LZ78 phrase exceeds declared output size");
        }
        output.push_back(static_cast<std::uint8_t>(symbol));
        dictionary.push_back({static_cast<std::uint32_t>(index64), symbol});
        steps += phrase.size() + 1;
    }

    if (output.size() != size) {
        throw Error("LZ78 stream ended before declared output size");
    }
    return output;
}

constexpr unsigned kPpmMaxOrder = 6;
constexpr std::uint32_t kPpmRescaleThreshold = 8192;

struct PpmNode {
    std::uint8_t symbol = 0;
    std::uint32_t count = 0;
    std::int32_t next = -1;
};

struct PpmContext {
    std::int32_t head = -1;
    std::uint32_t total = 0;
    std::uint16_t distinct = 0;
};

std::uint64_t ppm_key(std::span<const std::uint8_t> data, std::size_t position,
                      unsigned order) {
    std::uint64_t key = order;
    for (unsigned i = 0; i < order; ++i) {
        key = (key << 8) | data[position - order + i];
    }
    return key;
}

void ppm_rescale(PpmContext& context, std::vector<PpmNode>& nodes) {
    std::uint32_t total = 0;
    for (std::int32_t index = context.head; index >= 0; index = nodes[index].next) {
        PpmNode& node = nodes[static_cast<std::size_t>(index)];
        node.count = (node.count + 1) >> 1;
        total += node.count;
    }
    context.total = total;
}

void ppm_update(PpmContext& context, std::vector<PpmNode>& nodes,
                std::uint8_t symbol) {
    for (std::int32_t index = context.head; index >= 0; index = nodes[index].next) {
        PpmNode& node = nodes[static_cast<std::size_t>(index)];
        if (node.symbol == symbol) {
            ++node.count;
            ++context.total;
            if (context.total > kPpmRescaleThreshold) {
                ppm_rescale(context, nodes);
            }
            return;
        }
    }
    nodes.push_back(PpmNode{symbol, 1, context.head});
    context.head = static_cast<std::int32_t>(nodes.size() - 1);
    ++context.distinct;
    ++context.total;
    if (context.total > kPpmRescaleThreshold) {
        ppm_rescale(context, nodes);
    }
}

bool ppm_encode_context(ArithmeticEncoder& encoder, const PpmContext* context,
                        const std::vector<PpmNode>& nodes, std::uint8_t symbol) {
    const std::uint32_t escape =
        context == nullptr ? 1u : std::max<std::uint32_t>(1u, context->distinct);
    const std::uint32_t total = (context == nullptr ? 0u : context->total) + escape;
    std::uint32_t cumulative = 0;
    if (context != nullptr) {
        for (std::int32_t index = context->head; index >= 0; index = nodes[index].next) {
            const PpmNode& node = nodes[static_cast<std::size_t>(index)];
            if (node.symbol == symbol) {
                encoder.encode(cumulative, cumulative + node.count, total);
                return true;
            }
            cumulative += node.count;
        }
    }
    encoder.encode(cumulative, total, total);
    return false;
}

std::uint8_t ppm_decode_context(ArithmeticDecoder& decoder,
                                const PpmContext* context,
                                const std::vector<PpmNode>& nodes,
                                bool& escaped) {
    const std::uint32_t escape =
        context == nullptr ? 1u : std::max<std::uint32_t>(1u, context->distinct);
    const std::uint32_t total = (context == nullptr ? 0u : context->total) + escape;
    const std::uint32_t target = decoder.target(total);
    std::uint32_t cumulative = 0;
    if (context != nullptr) {
        for (std::int32_t index = context->head; index >= 0; index = nodes[index].next) {
            const PpmNode& node = nodes[static_cast<std::size_t>(index)];
            if (target < cumulative + node.count) {
                decoder.decode(cumulative, cumulative + node.count, total);
                escaped = false;
                return node.symbol;
            }
            cumulative += node.count;
        }
    }
    decoder.decode(cumulative, total, total);
    escaped = true;
    return 0;
}

std::vector<std::uint8_t> encode_ppm(std::span<const std::uint8_t> data,
                                     unsigned order, std::uint64_t& steps) {
    if (order > kPpmMaxOrder) {
        throw Error("PPM context order must be between 0 and 6");
    }
    std::unordered_map<std::uint64_t, PpmContext> contexts;
    contexts.reserve(std::min<std::size_t>(data.size(), 1u << 20));
    std::vector<PpmNode> nodes;
    nodes.reserve(std::min<std::size_t>(data.size() * (order + 1), 1u << 22));

    ArithmeticEncoder encoder;
    std::array<PpmContext*, kPpmMaxOrder + 1> current{};
    for (std::size_t position = 0; position < data.size(); ++position) {
        const unsigned highest = static_cast<unsigned>(
            std::min<std::size_t>(order, position));
        for (unsigned level = 0; level <= highest; ++level) {
            const std::uint64_t key = ppm_key(data, position, level);
            auto [entry, inserted] = contexts.try_emplace(key);
            (void)inserted;
            current[level] = &entry->second;
        }

        bool coded = false;
        for (unsigned level = highest + 1; level-- > 0;) {
            ++steps;
            if (ppm_encode_context(encoder, current[level], nodes, data[position])) {
                coded = true;
                break;
            }
        }
        if (!coded) {
            encoder.encode(data[position], data[position] + 1u, 256);
            ++steps;
        }

        for (unsigned level = 0; level <= highest; ++level) {
            ppm_update(*current[level], nodes, data[position]);
            ++steps;
        }
    }
    return encoder.finish();
}

std::vector<std::uint8_t> decode_ppm(std::span<const std::uint8_t> payload,
                                     std::uint64_t size, unsigned order,
                                     std::uint64_t& steps) {
    if (order > kPpmMaxOrder) {
        throw Error("PPM stream has an invalid context order");
    }
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(size));
    if (size == 0) {
        return output;
    }

    std::unordered_map<std::uint64_t, PpmContext> contexts;
    contexts.reserve(std::min<std::size_t>(static_cast<std::size_t>(size), 1u << 20));
    std::vector<PpmNode> nodes;
    nodes.reserve(std::min<std::size_t>(
        static_cast<std::size_t>(size) * (order + 1), 1u << 22));

    ArithmeticDecoder decoder(payload);
    std::array<PpmContext*, kPpmMaxOrder + 1> current{};
    while (output.size() < size) {
        const unsigned highest = static_cast<unsigned>(
            std::min<std::size_t>(order, output.size()));
        for (unsigned level = 0; level <= highest; ++level) {
            const std::uint64_t key = ppm_key(output, output.size(), level);
            auto [entry, inserted] = contexts.try_emplace(key);
            (void)inserted;
            current[level] = &entry->second;
        }

        std::uint8_t symbol = 0;
        bool decoded = false;
        for (unsigned level = highest + 1; level-- > 0;) {
            ++steps;
            bool escaped = false;
            const std::uint8_t candidate =
                ppm_decode_context(decoder, current[level], nodes, escaped);
            if (!escaped) {
                symbol = candidate;
                decoded = true;
                break;
            }
        }
        if (!decoded) {
            const std::uint32_t target = decoder.target(256);
            symbol = static_cast<std::uint8_t>(target);
            decoder.decode(target, target + 1u, 256);
            ++steps;
        }

        for (unsigned level = 0; level <= highest; ++level) {
            ppm_update(*current[level], nodes, symbol);
            ++steps;
        }
        output.push_back(symbol);
    }
    return output;
}

constexpr std::uint32_t kMixScale = 4096;
constexpr std::int64_t kMixWeightMin = 1 << 10;
constexpr std::int64_t kMixWeightMax = 1 << 18;

struct MixExpert {
    unsigned order = 0;
    std::vector<std::uint16_t> zeros;
    std::vector<std::uint16_t> ones;

    explicit MixExpert(unsigned requested_order)
        : order(requested_order),
          zeros(static_cast<std::size_t>(1) << requested_order, 0),
          ones(static_cast<std::size_t>(1) << requested_order, 0) {}
};

std::uint32_t mix_prediction(const MixExpert& expert, std::uint64_t history) {
    const std::uint64_t mask = (1ull << expert.order) - 1ull;
    const std::size_t index = static_cast<std::size_t>(history & mask);
    const std::uint64_t zero = expert.zeros[index];
    const std::uint64_t one = expert.ones[index];
    const std::uint64_t probability =
        ((one + 1) * kMixScale) / (zero + one + 2);
    return static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(probability, 1, kMixScale - 1));
}

void mix_update(MixExpert& expert, std::uint64_t history, unsigned bit) {
    const std::uint64_t mask = (1ull << expert.order) - 1ull;
    const std::size_t index = static_cast<std::size_t>(history & mask);
    std::uint16_t& count = bit == 0 ? expert.zeros[index] : expert.ones[index];
    if (count != std::numeric_limits<std::uint16_t>::max()) {
        ++count;
    }
    if (static_cast<std::uint32_t>(expert.zeros[index]) +
            expert.ones[index] >
        60000u) {
        expert.zeros[index] =
            static_cast<std::uint16_t>((expert.zeros[index] + 1u) >> 1);
        expert.ones[index] =
            static_cast<std::uint16_t>((expert.ones[index] + 1u) >> 1);
    }
}

std::vector<MixExpert> make_mix_experts() {
    std::vector<MixExpert> experts;
    for (const unsigned order : {0u, 1u, 2u, 3u, 4u, 6u, 8u}) {
        experts.emplace_back(order);
    }
    return experts;
}

std::uint32_t mix_combine(const std::vector<MixExpert>& experts,
                          const std::vector<std::uint32_t>& predictions,
                          const std::vector<std::int64_t>& weights) {
    std::int64_t weighted = 0;
    std::int64_t total = 0;
    for (std::size_t i = 0; i < experts.size(); ++i) {
        weighted += weights[i] * static_cast<std::int64_t>(predictions[i]);
        total += weights[i];
    }
    if (total == 0) {
        return kMixScale / 2;
    }
    const std::int64_t value = weighted / total;
    return static_cast<std::uint32_t>(
        std::clamp<std::int64_t>(value, 1, kMixScale - 1));
}

void mix_adapt(std::vector<std::int64_t>& weights,
               const std::vector<std::uint32_t>& predictions,
               std::uint32_t probability, unsigned bit) {
    const std::int64_t error =
        (bit == 0 ? 0 : static_cast<std::int64_t>(kMixScale)) -
        static_cast<std::int64_t>(probability);
    for (std::size_t i = 0; i < weights.size(); ++i) {
        const std::int64_t delta =
            (error * static_cast<std::int64_t>(predictions[i])) >> 16;
        weights[i] = std::clamp(weights[i] + delta, kMixWeightMin,
                                kMixWeightMax);
    }
}

std::vector<std::uint8_t> encode_mix(std::span<const std::uint8_t> data,
                                     std::uint64_t& steps) {
    std::vector<MixExpert> experts = make_mix_experts();
    std::vector<std::int64_t> weights(experts.size(), 1 << 16);
    std::vector<std::uint32_t> predictions(experts.size(), kMixScale / 2);
    std::uint64_t history = 0;
    ArithmeticEncoder encoder;

    for (const std::uint8_t byte : data) {
        for (int shift = 7; shift >= 0; --shift) {
            const unsigned bit = (byte >> shift) & 1u;
            for (std::size_t i = 0; i < experts.size(); ++i) {
                predictions[i] = mix_prediction(experts[i], history);
                ++steps;
            }
            const std::uint32_t probability =
                mix_combine(experts, predictions, weights);
            if (bit == 0) {
                encoder.encode(0, kMixScale - probability, kMixScale);
            } else {
                encoder.encode(kMixScale - probability, kMixScale, kMixScale);
            }
            mix_adapt(weights, predictions, probability, bit);
            for (MixExpert& expert : experts) {
                mix_update(expert, history, bit);
                ++steps;
            }
            history = (history << 1) | bit;
        }
    }
    return encoder.finish();
}

std::vector<std::uint8_t> decode_mix(std::span<const std::uint8_t> payload,
                                     std::uint64_t size, std::uint64_t& steps) {
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(size));
    if (size == 0) {
        return output;
    }

    std::vector<MixExpert> experts = make_mix_experts();
    std::vector<std::int64_t> weights(experts.size(), 1 << 16);
    std::vector<std::uint32_t> predictions(experts.size(), kMixScale / 2);
    std::uint64_t history = 0;
    ArithmeticDecoder decoder(payload);

    for (std::uint64_t byte_index = 0; byte_index < size; ++byte_index) {
        std::uint8_t byte = 0;
        for (int shift = 7; shift >= 0; --shift) {
            for (std::size_t i = 0; i < experts.size(); ++i) {
                predictions[i] = mix_prediction(experts[i], history);
                ++steps;
            }
            const std::uint32_t probability =
                mix_combine(experts, predictions, weights);
            const std::uint32_t target = decoder.target(kMixScale);
            const unsigned bit = target < kMixScale - probability ? 0u : 1u;
            if (bit == 0) {
                decoder.decode(0, kMixScale - probability, kMixScale);
            } else {
                decoder.decode(kMixScale - probability, kMixScale, kMixScale);
            }
            mix_adapt(weights, predictions, probability, bit);
            for (MixExpert& expert : experts) {
                mix_update(expert, history, bit);
                ++steps;
            }
            history = (history << 1) | bit;
            byte = static_cast<std::uint8_t>((byte << 1) | bit);
        }
        output.push_back(byte);
    }
    return output;
}

struct SamState {
    int link = -1;
    int length = 0;
    int first_end = -1;
    std::vector<std::pair<std::uint8_t, int>> next;
};

int sam_find(const std::vector<SamState>& states, int state, std::uint8_t symbol) {
    for (const auto& edge : states[state].next) {
        if (edge.first == symbol) {
            return edge.second;
        }
    }
    return -1;
}

void sam_set(std::vector<SamState>& states, int state, std::uint8_t symbol, int target) {
    for (auto& edge : states[state].next) {
        if (edge.first == symbol) {
            edge.second = target;
            return;
        }
    }
    states[state].next.push_back({symbol, target});
}

int sam_extend(std::vector<SamState>& states, int last, std::uint8_t symbol) {
    const int current = static_cast<int>(states.size());
    const int current_end = states[last].length;
    states.push_back({-1, current_end + 1, current_end, {}});

    int p = last;
    while (p != -1 && sam_find(states, p, symbol) == -1) {
        sam_set(states, p, symbol, current);
        p = states[p].link;
    }

    if (p == -1) {
        states[current].link = 0;
        return current;
    }

    const int q = sam_find(states, p, symbol);
    if (states[p].length + 1 == states[q].length) {
        states[current].link = q;
        return current;
    }

    const int clone = static_cast<int>(states.size());
    SamState clone_state;
    clone_state.link = states[q].link;
    clone_state.length = states[p].length + 1;
    clone_state.first_end = states[q].first_end;
    clone_state.next = states[q].next;
    states.push_back(std::move(clone_state));

    while (p != -1 && sam_find(states, p, symbol) == q) {
        sam_set(states, p, symbol, clone);
        p = states[p].link;
    }
    states[q].link = clone;
    states[current].link = clone;
    return current;
}

struct Lz76Phrase {
    std::size_t match = 0;
    std::size_t source = 0;
    std::uint8_t literal = 0;
};

std::vector<Lz76Phrase> parse_lz76(std::span<const std::uint8_t> data) {
    std::vector<Lz76Phrase> phrases;
    if (data.empty()) {
        return phrases;
    }
    if (data.size() > kLz76Limit) {
        throw Error("LZ76 input exceeds the 1 MiB analysis limit");
    }

    std::vector<SamState> states;
    states.reserve(data.size() * 2 + 1);
    states.push_back(SamState{});
    int last = 0;
    std::size_t position = 0;
    while (position < data.size()) {
        int state = 0;
        std::size_t matched = 0;
        while (position + matched < data.size()) {
            const int next = sam_find(states, state, data[position + matched]);
            if (next == -1) {
                break;
            }
            state = next;
            ++matched;
        }
        const std::size_t remaining = data.size() - position;
        // A phrase is always a match followed by one literal. If the match
        // reaches the end of the input, keep the final byte as that literal.
        const std::size_t match = std::min(matched, remaining - 1);

        Lz76Phrase parsed;
        parsed.match = match;
        parsed.literal = data[position + match];
        if (match != 0) {
            const int end = states[state].first_end;
            if (end < static_cast<int>(matched) - 1) {
                throw Error("internal LZ76 occurrence is shorter than its match");
            }
            // The matched prefix and its occurrence start together. Taking the
            // suffix of the state's longest string would be wrong when the
            // match was capped to leave a literal at the end of the input.
            parsed.source = static_cast<std::size_t>(end) - matched + 1;
            if (parsed.source + match > position) {
                throw Error("internal LZ76 occurrence overlaps its phrase");
            }
            for (std::size_t i = 0; i < match; ++i) {
                if (data[parsed.source + i] != data[position + i]) {
                    throw Error("internal LZ76 occurrence mismatch");
                }
            }
        }
        phrases.push_back(parsed);

        const std::size_t phrase = match + 1;
        for (std::size_t i = 0; i < phrase; ++i) {
            last = sam_extend(states, last, data[position + i]);
        }
        position += phrase;
    }
    return phrases;
}

unsigned bit_width(std::uint64_t value) {
    unsigned width = 0;
    while (value != 0) {
        ++width;
        value >>= 1;
    }
    return width;
}

}  // namespace

std::uint64_t lz76_phrase_count(std::span<const std::uint8_t> data) {
    return static_cast<std::uint64_t>(parse_lz76(data).size());
}

std::vector<std::uint8_t> encode_lz76(std::span<const std::uint8_t> data,
                                      std::uint64_t& steps) {
    const std::vector<Lz76Phrase> phrases = parse_lz76(data);
    BitWriter writer;
    std::size_t position = 0;
    for (const Lz76Phrase& phrase : phrases) {
        put_gamma(writer, static_cast<std::uint64_t>(phrase.match) + 1);
        if (phrase.match != 0) {
            if (position == 0 || phrase.source >= position) {
                throw Error("invalid LZ76 source position");
            }
            const unsigned width = bit_width(static_cast<std::uint64_t>(position - 1));
            writer.put_bits(static_cast<std::uint64_t>(phrase.source), width);
        }
        writer.put_bits(phrase.literal, 8);
        position += phrase.match + 1;
        steps += phrase.match + 1;
    }
    return writer.take();
}

std::vector<std::uint8_t> decode_lz76(std::span<const std::uint8_t> payload,
                                      std::uint64_t size,
                                      std::uint64_t& steps) {
    if (size > kLz76Limit) {
        throw Error("LZ76 output exceeds the 1 MiB analysis limit");
    }

    BitReader reader(payload);
    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(size));
    while (output.size() < size) {
        if (reader.past_end()) {
            throw Error("truncated LZ76 phrase");
        }
        const std::uint64_t encoded_match = get_gamma(reader);
        if (encoded_match == 0) {
            throw Error("invalid LZ76 match length");
        }
        const std::uint64_t match = encoded_match - 1;
        if (match > size - output.size()) {
            throw Error("LZ76 match exceeds declared output size");
        }
        if (match != 0) {
            if (output.empty()) {
                throw Error("LZ76 match has no source history");
            }
            const unsigned width = bit_width(static_cast<std::uint64_t>(output.size() - 1));
            const std::uint64_t source = reader.get_bits(width);
            if (reader.past_end()) {
                throw Error("truncated LZ76 source pointer");
            }
            if (source > output.size() || match > output.size() - source) {
                throw Error("invalid LZ76 source pointer");
            }
            for (std::uint64_t i = 0; i < match; ++i) {
                output.push_back(output[static_cast<std::size_t>(source + i)]);
            }
        }
        const std::uint8_t literal = static_cast<std::uint8_t>(reader.get_bits(8));
        if (reader.past_end()) {
            throw Error("truncated LZ76 literal");
        }
        output.push_back(literal);
        steps += match + 1;
    }
    return output;
}

std::string model_label(const ModelSpec& spec) {
    switch (spec.id) {
    case ModelId::stored:
        return "stored";
    case ModelId::order_k:
        return "order-" + std::to_string(spec.order);
    case ModelId::lzss:
        return "lzss";
    case ModelId::lz78:
        return "lz78";
    case ModelId::lz76:
        return "lz76";
    case ModelId::ppm:
        return "ppm-" + std::to_string(spec.order);
    case ModelId::mix:
        return "mix";
    }
    return "unknown";
}

EncodedModel encode_model(const ModelSpec& spec, std::span<const std::uint8_t> data) {
    if (data.size() > kMaxDecodedBytes) {
        throw Error("input exceeds the 512 MiB model safety limit");
    }

    EncodedModel result;
    std::vector<std::uint8_t> payload;
    unsigned config = 0;
    switch (spec.id) {
    case ModelId::stored:
        payload.assign(data.begin(), data.end());
        result.decode_steps = data.size();
        break;
    case ModelId::order_k:
        if (spec.order > 8) {
            throw Error("order-k context order must be between 0 and 8");
        }
        config = spec.order;
        payload = encode_order_k(data, spec.order, result.decode_steps);
        break;
    case ModelId::lzss:
        payload = encode_lzss(data, result.decode_steps);
        break;
    case ModelId::lz78:
        payload = encode_lz78(data, result.decode_steps);
        break;
    case ModelId::lz76:
        if (data.size() > kLz76Limit) {
            throw Error("LZ76 input exceeds the 1 MiB analysis limit");
        }
        payload = encode_lz76(data, result.decode_steps);
        break;
    case ModelId::ppm:
        if (spec.order > 6) {
            throw Error("PPM context order must be between 0 and 6");
        }
        if (data.size() > kPpmLimit) {
            throw Error("PPM input exceeds the 1 MiB analysis limit");
        }
        config = spec.order;
        payload = encode_ppm(data, spec.order, result.decode_steps);
        break;
    case ModelId::mix:
        if (data.size() > kMixLimit) {
            throw Error("context mixture input exceeds the 1 MiB analysis limit");
        }
        payload = encode_mix(data, result.decode_steps);
        break;
    }

    const std::vector<std::uint8_t> header =
        make_header(spec.id, config, static_cast<std::uint64_t>(data.size()));
    result.header_bytes = header.size();
    append_bytes(result.bytes, header, payload);
    return result;
}

DecodedModel decode_model(std::span<const std::uint8_t> encoded) {
    const ParsedHeader header = parse_header(encoded);
    DecodedModel result;

    switch (header.id) {
    case ModelId::stored:
        if (header.config != 0) {
            throw Error("stored stream has an invalid configuration field");
        }
        if (header.payload.size() != header.size) {
            throw Error("stored payload length does not match declared size");
        }
        result.data.assign(header.payload.begin(), header.payload.end());
        result.decode_steps = result.data.size();
        break;
    case ModelId::order_k:
        if (header.config > 8) {
            throw Error("order-k stream has an invalid order");
        }
        result.data = decode_order_k(header.payload, header.size, header.config,
                                     result.decode_steps);
        break;
    case ModelId::lzss:
        if (header.config != 0) {
            throw Error("LZSS stream has an invalid configuration field");
        }
        result.data = decode_lzss(header.payload, header.size, result.decode_steps);
        break;
    case ModelId::lz78:
        if (header.config != 0) {
            throw Error("LZ78 stream has an invalid configuration field");
        }
        result.data = decode_lz78(header.payload, header.size, result.decode_steps);
        break;
    case ModelId::lz76:
        if (header.config != 0) {
            throw Error("LZ76 stream has an invalid configuration field");
        }
        result.data = decode_lz76(header.payload, header.size, result.decode_steps);
        break;
    case ModelId::ppm:
        if (header.size > kPpmLimit) {
            throw Error("PPM output exceeds the 1 MiB analysis limit");
        }
        result.data = decode_ppm(header.payload, header.size, header.config,
                                 result.decode_steps);
        break;
    case ModelId::mix:
        if (header.config != 0) {
            throw Error("context mixture stream has an invalid configuration field");
        }
        if (header.size > kMixLimit) {
            throw Error("context mixture output exceeds the 1 MiB analysis limit");
        }
        result.data = decode_mix(header.payload, header.size, result.decode_steps);
        break;
    }
    return result;
}

std::uint64_t lz78_phrase_count(std::span<const std::uint8_t> data) {
    const std::vector<Lz78Pair> pairs = parse_lz78(data);
    if (pairs.empty()) {
        return 0;
    }
    return pairs.back().symbol == 256 ? pairs.size() - 1 : pairs.size();
}

}  // namespace cx::detail
