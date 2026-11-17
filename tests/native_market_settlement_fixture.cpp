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
}
