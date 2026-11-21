#pragma once
#include "market_clearing.hpp"
#include "trade_market_sales.hpp"
#include <optional>

namespace coc {
class BankSettlement;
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
                          Row market_region = missing, TradeMarketSales* trade_sales = nullptr,
                          BankSettlement* bank_accounts = nullptr);
    double settle(const MarketFill& fill, std::optional<uint64_t> turn = {}, double food_for_home = 0);
    void save();
private:
    World& world;
    uint32_t good;
    bool is_food;
    bool consumption;
    bool transport = false;
    Row good_name = missing, journal_purpose = missing;
    Row market_region;
    TradeMarketSales* trade_sales;
    BankSettlement* bank_accounts;
    std::vector<Row> stock_cells, export_cells, foreign_cells, parked_cells, cost_cells;
    std::vector<double> costs, exports, foreign, parked, food_purchased;
    std::vector<uint8_t> changed, changed_export, changed_foreign, changed_parked, changed_food;
    std::vector<uint8_t> bound, touched_flags;
    std::vector<Row> touched;
    void bind_actor(Row actor);
    void touch(Row actor);
};
}
