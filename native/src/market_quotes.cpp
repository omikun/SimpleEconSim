#include "market_quotes.hpp"
#include <algorithm>

namespace coc {
AskTerms market_ask_terms(double reference, double stock, double maximum,
                          double hungry, double lower, double upper) {
    double scarcity = 1.10 - .30 * std::clamp(stock / std::max(1.0, maximum), 0.0, 1.0);
    double urgency = std::max(0.0, 1.0 - .12 * hungry);
    double multiplier = std::max(lower, std::min(upper, scarcity * urgency));
    return {reference * multiplier, scarcity, urgency, multiplier};
}
double market_base_bid_limit(double reference, double demand_ratio,
                             double hungry, bool household_food) {
    double pressure = std::clamp(demand_ratio - 1.0, 0.0, 2.0);
    double premium = std::min(.50, pressure * .20);
    double need = household_food ? std::min(.75, std::max(0.0, hungry * .05)) : 0.0;
    return reference * (1.0 + std::max(premium, need));
}
}
