#pragma once

namespace coc {
struct MarketCreditInputs {
    double capacity, recent_result, expected_result, interest_rate;
    int loss_turns, loss_limit;
    bool alive, closed, government, recent_known, outlook_available, expected_known;
};
struct MarketCreditLimit { bool available; double amount; };
// outlook_available indicates whether the native caller has computed an
// outlook; expected_known distinguishes Python's None from a numeric outlook.
MarketCreditLimit market_credit_limit(const MarketCreditInputs& input);
}
