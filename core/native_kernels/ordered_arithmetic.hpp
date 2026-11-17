#pragma once
#include <cmath>
#include <cstdint>

// Shared ordered accumulation for the Python adapter and standalone engine.
struct OrderedArithmetic {
    double high = 0, correction = 0;
    int64_t integer = 0;
    bool floating = false;
    void add(double value, bool is_float) {
        if (!floating && !is_float) { integer += static_cast<int64_t>(value); return; }
        if (!floating) {
            floating = true;
            high = static_cast<double>(integer) + value;
            return;
        }
        if (!is_float) { high += value; return; }
        double next = high + value;
        correction += std::fabs(high) >= std::fabs(value)
                    ? (high - next) + value : (value - next) + high;
        high = next;
    }
    double value() const {
        if (!floating) return static_cast<double>(integer);
        double result = high;
        if (correction != 0 && std::isfinite(correction)) result += correction;
        return result;
    }
};
