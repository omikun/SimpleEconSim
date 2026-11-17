#pragma once
#include "market_clearing.hpp"

namespace coc {
// Columns describe one good in one market, indexed by actor row. This stage
// only handles domestic inventory and cash; import wallets use another path.
struct MarketInventory {
    std::vector<double> cash, stock, cost_basis;
};
void settle_local_fill(MarketInventory& inventory, const MarketFill& fill);

// Binds a commodity to the live actor columns. Saving writes only changed
// inventory and cost cells, including actors that do not consume meals.
class WorldMarketSettlement {
public:
    WorldMarketSettlement(World& world, uint32_t good, bool is_food, bool consumption = false);
    void settle(const MarketFill& fill);
    void save();
private:
    World& world;
    uint32_t good;
    bool is_food;
    bool consumption;
    std::vector<Row> stock_cells, cost_cells;
    std::vector<double> costs, food_purchased;
    std::vector<uint8_t> changed, changed_food;
};
}
