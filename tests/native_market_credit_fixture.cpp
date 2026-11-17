#include "market_credit.hpp"
#include <iomanip>
#include <iostream>
int main() {
    coc::MarketCreditInputs v{};
    int alive, closed, government, recent, available, expected;
    std::cout << std::setprecision(17);
    while (std::cin >> v.capacity >> v.recent_result >> v.expected_result >> v.interest_rate >> v.loss_turns >> v.loss_limit
           >> alive >> closed >> government >> recent >> available >> expected) {
        v.alive = alive; v.closed = closed; v.government = government;
        v.recent_known = recent; v.outlook_available = available; v.expected_known = expected;
        auto result = coc::market_credit_limit(v);
        std::cout << result.available << ' ' << result.amount << '\n';
    }
}
