#pragma once
#include "market_clearing.hpp"
#include "trade_market_sales.hpp"

namespace coc {
// Columns describe one good in one market, indexed by actor row.
struct MarketInventory {
    std::vector<double> cash, stock, cost_basis;
};
void settle_local_fill(MarketInventory& inventory, const MarketFill& fill);

// Binds a commodity to the live actor columns. Saving writes only changed
// inventory, trader export/import cargo, and cost cells.
class WorldMarketSettlement {
public:
    WorldMarketSettlement(World& world, uint32_t good, bool is_food, bool consumption = false,
                          Row market_region = missing, TradeMarketSales* trade_sales = nullptr);
    void settle(const MarketFill& fill);
    double seller_receipt(Row seller) const { return settled_receipts.at(seller); }
    void save();
private:
    World& world;
    uint32_t good;
    bool is_food;
    bool consumption;
    Row market_region;
    TradeMarketSales* trade_sales;
    std::vector<Row> stock_cells, export_cells, foreign_cells, parked_cells, cost_cells;
    std::vector<double> costs, exports, foreign, parked, food_purchased, settled_receipts;
    std::vector<uint8_t> changed, changed_export, changed_foreign, changed_parked, changed_food;
};
}
