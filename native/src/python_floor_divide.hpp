#pragma once
#include <cmath>

namespace coc {
// Match CPython float floor division, including values near integer boundaries.
inline double python_floor_divide(double value, double divisor) {
    double remainder = std::fmod(value, divisor);
    double quotient = (value - remainder) / divisor;
    if (remainder && ((divisor < 0) != (remainder < 0))) quotient -= 1;
    if (quotient == 0) return std::copysign(0.0, value / divisor);
    double result = std::floor(quotient);
    return quotient - result > .5 ? result + 1 : result;
}
}
