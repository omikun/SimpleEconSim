#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>

// statistics.mean accumulates exact binary rational values before division.
// Fixed limbs cover the full double exponent range plus 64 bits of count;
// unlike summing rounded doubles, this also preserves cancellation and ties.
class ExactMean {
    using Limbs = std::array<uint64_t, 35>;
    Limbs positive{}, negative{};
    uint64_t count = 0;
    static void add_word(Limbs& sum, size_t index, uint64_t value) {
        while (value) {
            if (index == sum.size()) throw std::overflow_error("Exact mean accumulator exhausted");
            uint64_t before = sum[index];
            sum[index++] += value;
            value = sum[index - 1] < before;
        }
    }
public:
    void add(double value) {
        if (!std::isfinite(value) || count == UINT64_MAX) throw std::overflow_error("Unsupported exact mean input");
        ++count;
        uint64_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        auto& sum = bits >> 63 ? negative : positive;
        uint64_t exponent = (bits >> 52) & 2047;
        uint64_t mantissa = bits & ((uint64_t(1) << 52) - 1);
        if (exponent) mantissa |= uint64_t(1) << 52;
        size_t shift = exponent ? exponent - 1 : 0;
        add_word(sum, shift / 64, mantissa << (shift % 64));
        if (shift % 64) add_word(sum, shift / 64 + 1, mantissa >> (64 - shift % 64));
    }
    double value() const {
        if (!count) return 0;
        bool below = false;
        for (size_t i = positive.size(); i-- > 0;)
            if (positive[i] != negative[i]) { below = positive[i] < negative[i]; break; }
        const auto& high = below ? negative : positive;
        const auto& low = below ? positive : negative;
        Limbs magnitude{};
        uint64_t borrow = 0;
        for (size_t i = 0; i < magnitude.size(); ++i) {
            auto sub = static_cast<unsigned __int128>(low[i]) + borrow;
            magnitude[i] = high[i] - uint64_t(sub);
            borrow = static_cast<unsigned __int128>(high[i]) < sub;
        }
        uint64_t remainder = 0;
        for (size_t i = magnitude.size(); i-- > 0;) {
            auto dividend = (static_cast<unsigned __int128>(remainder) << 64) | magnitude[i];
            magnitude[i] = dividend / count;
            remainder = dividend % count;
        }
        size_t bit_count = 0;
        for (size_t i = magnitude.size(); i-- > 0;) if (magnitude[i]) {
            bit_count = i * 64 + 64 - __builtin_clzll(magnitude[i]);
            break;
        }
        size_t shift = bit_count > 53 ? bit_count - 53 : 0;
        uint64_t mantissa = magnitude[shift / 64] >> (shift % 64);
        if (shift % 64) mantissa |= magnitude[shift / 64 + 1] << (64 - shift % 64);
        bool round_up;
        if (!shift) {
            auto twice = static_cast<unsigned __int128>(remainder) * 2;
            round_up = twice > count || (twice == count && (mantissa & 1));
        } else {
            bool half = (magnitude[(shift - 1) / 64] >> ((shift - 1) % 64)) & 1;
            bool tail = remainder != 0;
            for (size_t i = 0; i < (shift - 1) / 64; ++i) tail |= magnitude[i] != 0;
            auto bits = (shift - 1) % 64;
            if (bits) tail |= (magnitude[(shift - 1) / 64] & ((uint64_t(1) << bits) - 1)) != 0;
            round_up = half && (tail || (mantissa & 1));
        }
        if (round_up) ++mantissa;
        double result = std::ldexp(double(mantissa), int(shift) - 1074);
        return below ? -result : result;
    }
};
