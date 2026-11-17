#include "market_credit.hpp"
#include <algorithm>

namespace coc {
MarketCreditLimit market_credit_limit(const MarketCreditInputs& v) {
    if (v.capacity <= 0 || !v.alive || v.closed) return {true, 0};
    if (v.government || v.loss_turns < v.loss_limit || (v.recent_known && v.recent_result > 1e-9))
        return {true, v.capacity};
    if (!v.outlook_available) return {false, 0};
    if (!v.expected_known || v.expected_result <= 1e-9) return {true, 0};
    double limit = v.capacity;
    if (v.interest_rate > 0)
        limit = std::min(limit, std::max(0.0, v.expected_result - 1e-8) / v.interest_rate);
    return {true, limit};
}
}
