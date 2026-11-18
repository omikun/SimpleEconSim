#pragma once
#include "market_results.hpp"
#include "market_sales.hpp"
#include "bank_settlement.hpp"
#include "consumption.hpp"
#include "nutrition.hpp"
#include "trade_market_sales.hpp"

namespace coc {
class ActorOrder;
void clear_local_goods(World& world, BankSettlement& banks, const Consumption& consumption,
                       const Nutrition& nutrition, const ActorOrder& order,
                       MarketResults& results, MarketSales& sales, Row region, uint64_t turn,
                       RecordWriter* evidence = nullptr, TradeMarketSales* trade_sales = nullptr);
}
