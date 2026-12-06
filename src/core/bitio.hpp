#pragma once

#include "cx/cx.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace cx::detail {

class BitWriter {
public:
    void put(unsigned bit) {
        current_ = static_cast<std::uint8_t>((current_ << 1) | (bit & 1u));
        if (++used_ == 8) {
            bytes_.push_back(current_);
            current_ = 0;
            used_ = 0;
        }
    }

    void put_bits(std::uint64_t value, unsigned count) {
        for (unsigned i = count; i > 0; --i) {
            put(static_cast<unsigned>((value >> (i - 1)) & 1u));
        }
    }

    std::vector<std::uint8_t> take() {
        if (used_ != 0) {
            current_ = static_cast<std::uint8_t>(current_ << (8 - used_));
            bytes_.push_back(current_);
            current_ = 0;
            used_ = 0;
        }
        return std::move(bytes_);
    }

    std::uint64_t bit_count() const {
        return static_cast<std::uint64_t>(bytes_.size()) * 8u + used_;
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::uint8_t current_ = 0;
    unsigned used_ = 0;
};

class BitReader {
public:
    explicit BitReader(std::span<const std::uint8_t> data) : data_(data) {}

    unsigned get() {
        if (bit_pos_ == 8) {
            if (pos_ >= data_.size()) {
                past_end_ = true;
                return 0;
            }
            current_ = data_[pos_++];
            bit_pos_ = 0;
        }
        return (current_ >> (7 - bit_pos_++)) & 1u;
    }

    std::uint64_t get_bits(unsigned count) {
        std::uint64_t value = 0;
        for (unsigned i = 0; i < count; ++i) {
            value = (value << 1) | get();
        }
        return value;
    }

    bool past_end() const { return past_end_; }
    std::size_t bytes_read() const { return pos_; }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    std::uint8_t current_ = 0;
    unsigned bit_pos_ = 8;
    bool past_end_ = false;
};

class ArithmeticEncoder {
public:
    void encode(std::uint32_t cumulative_low,
                std::uint32_t cumulative_high,
                std::uint32_t total) {
        if (total == 0 || cumulative_low >= cumulative_high || cumulative_high > total) {
            throw Error("invalid arithmetic model interval");
        }

        const std::uint64_t range = static_cast<std::uint64_t>(high_) - low_ + 1;
        high_ = low_ + static_cast<std::uint32_t>(
                            (range * cumulative_high) / total - 1);
        low_ = low_ + static_cast<std::uint32_t>(
                           (range * cumulative_low) / total);

        for (;;) {
            if (high_ < kHalf) {
                output_with_pending(0);
            } else if (low_ >= kHalf) {
                output_with_pending(1);
                low_ -= kHalf;
                high_ -= kHalf;
            } else if (low_ >= kFirstQuarter && high_ < kThirdQuarter) {
                ++pending_;
                low_ -= kFirstQuarter;
                high_ -= kFirstQuarter;
            } else {
                break;
            }
            low_ <<= 1;
            high_ = (high_ << 1) | 1u;
        }
    }

    std::vector<std::uint8_t> finish() {
        ++pending_;
        if (low_ < kFirstQuarter) {
            output_with_pending(0);
        } else {
            output_with_pending(1);
        }
        return writer_.take();
    }

private:
    static constexpr std::uint32_t kHalf = 0x80000000u;
    static constexpr std::uint32_t kFirstQuarter = 0x40000000u;
    static constexpr std::uint32_t kThirdQuarter = 0xC0000000u;

    void output_with_pending(unsigned bit) {
        writer_.put(bit);
        while (pending_ > 0) {
            writer_.put(bit ^ 1u);
            --pending_;
        }
    }

    std::uint32_t low_ = 0;
    std::uint32_t high_ = 0xFFFFFFFFu;
    std::uint64_t pending_ = 0;
    BitWriter writer_;
};

class ArithmeticDecoder {
public:
    explicit ArithmeticDecoder(std::span<const std::uint8_t> data) : reader_(data) {
        for (unsigned i = 0; i < 32; ++i) {
            code_ = (code_ << 1) | reader_.get();
        }
    }

    std::uint32_t target(std::uint32_t total) const {
        if (total == 0) {
            throw Error("invalid arithmetic model total");
        }
        const std::uint64_t range = static_cast<std::uint64_t>(high_) - low_ + 1;
        return static_cast<std::uint32_t>(
            ((static_cast<std::uint64_t>(code_ - low_) + 1) * total - 1) / range);
    }

    void decode(std::uint32_t cumulative_low,
                std::uint32_t cumulative_high,
                std::uint32_t total) {
        if (total == 0 || cumulative_low >= cumulative_high || cumulative_high > total) {
            throw Error("invalid arithmetic model interval");
        }

        const std::uint64_t range = static_cast<std::uint64_t>(high_) - low_ + 1;
        high_ = low_ + static_cast<std::uint32_t>(
                            (range * cumulative_high) / total - 1);
        low_ = low_ + static_cast<std::uint32_t>(
                           (range * cumulative_low) / total);

        for (;;) {
            if (high_ < kHalf) {
                // no offset
            } else if (low_ >= kHalf) {
                code_ -= kHalf;
                low_ -= kHalf;
                high_ -= kHalf;
            } else if (low_ >= kFirstQuarter && high_ < kThirdQuarter) {
                code_ -= kFirstQuarter;
                low_ -= kFirstQuarter;
                high_ -= kFirstQuarter;
            } else {
                break;
            }
            low_ <<= 1;
            high_ = (high_ << 1) | 1u;
            code_ = (code_ << 1) | reader_.get();
        }
    }

    bool past_end() const { return reader_.past_end(); }

private:
    static constexpr std::uint32_t kHalf = 0x80000000u;
    static constexpr std::uint32_t kFirstQuarter = 0x40000000u;
    static constexpr std::uint32_t kThirdQuarter = 0xC0000000u;

    std::uint32_t low_ = 0;
    std::uint32_t high_ = 0xFFFFFFFFu;
    std::uint32_t code_ = 0;
    BitReader reader_;
};

}  // namespace cx::detail
