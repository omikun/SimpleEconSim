#pragma once
#include "market_clearing.hpp"

namespace coc {
// Columns describe one good in one market, indexed by actor row. This stage
// only handles domestic inventory and cash; import wallets use another path.
struct MarketInventory {
    std::vector<double> cash, stock, cost_basis;
};
void settle_local_fill(MarketInventory& inventory, const MarketFill& fill);
}
