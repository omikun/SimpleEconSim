#pragma once
#include "market_results.hpp"
#include "bank_settlement.hpp"
#include "consumption.hpp"
#include "market_clearing.hpp"
#include "nutrition.hpp"
#include "trade_market_sales.hpp"

namespace coc {
class ActorOrder;
double market_foreign_sale_value(const World& world, Row region, Row actor, std::string_view good);
double market_resale_limit(const World& world, Row region, Row actor, std::string_view good);
struct LocalGoodsOrders {
    std::string good;
    uint32_t commodity;
    double reference;
    int64_t bids = 0, asks = 0;
    std::vector<MarketBuyOrder> buyers;
    std::vector<MarketSellOrder> sellers;
};
std::vector<LocalGoodsOrders> prepare_local_goods(World& world, BankSettlement& banks,
    const Consumption& consumption, const Nutrition& nutrition, const ActorOrder& order, Row region, uint64_t turn);
void clear_local_goods(World& world, BankSettlement& banks, const ActorOrder& order,
                       MarketResults& results, Row region, uint64_t turn, std::vector<LocalGoodsOrders> markets,
                       RecordWriter* evidence = nullptr, TradeMarketSales* trade_sales = nullptr);
}
