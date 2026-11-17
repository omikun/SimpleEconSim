#include "market_settlement.hpp"
#include <stdexcept>

int main() {
    coc::MarketInventory state{{100, 5}, {2, 8}, {3, 1}};
    coc::settle_local_fill(state, {0, 1, 1, 2, 4, 2.5});
    if (state.cash[0] != 90 || state.cash[1] != 15 ||
        state.stock[0] != 6 || state.stock[1] != 4 ||
        state.cost_basis[0] != 16.0 / 6.0) return 1;
    auto before = state;
    try {
        coc::settle_local_fill(state, {0, 1, 1, 2, 5, 2.5});
        return 2;
    } catch (const std::runtime_error&) {}
    if (state.cash != before.cash || state.stock != before.stock ||
        state.cost_basis != before.cost_basis) return 3;
    // Actor 1 sells first and uses the proceeds to buy from actor 3.
    coc::MarketInventory market{{0, 0, 10, 0}, {0, 2, 0, 2}, {0, 0, 0, 0}};
    auto cleared = coc::clear_local_live({{1, 1, 1, 2}, {3, 3, 1, 2}},
        {{2, 2, 1, 3, 10}, {1, 1, 1, 2, 0}}, 2,
        [&](coc::Row actor) { return market.cash[actor]; },
        [&](const coc::MarketFill& fill) { coc::settle_local_fill(market, fill); });
    if (cleared.units != 2 || cleared.paid != 4.5 || market.cash[1] != .5 ||
        market.cash[2] != 7.5 || market.cash[3] != 2 || market.stock[1] != 2) return 4;
}
