#include "market_funding.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
MarketFundingQuote market_funding_quote(double cash, double deposits, double target,
                                         double lending_capacity, bool frozen,
                                         double withdrawal_cap) {
    if (!std::isfinite(cash) || !std::isfinite(deposits) || !std::isfinite(target) ||
        !std::isfinite(lending_capacity) || !std::isfinite(withdrawal_cap))
        throw std::runtime_error("Invalid market funding input");
    cash = std::max(0.0, cash);
    deposits = std::max(0.0, deposits);
    if (frozen) deposits = std::min(deposits, std::max(0.0, withdrawal_cap));
    double withdrawal = std::min(deposits, std::max(0.0, target - cash));
    double required = std::max(0.0, target - cash - withdrawal);
    double capacity = required > 0 && !frozen ? std::max(0.0, lending_capacity) : 0.0;
    return {withdrawal, std::min(required, capacity), capacity, required,
            cash + deposits + capacity, required <= capacity + 1e-9};
}
}
