#pragma once
#include "market_results.hpp"
#include "market_sales.hpp"
#include "bank_settlement.hpp"
#include "consumption.hpp"
#include "nutrition.hpp"

namespace coc {
void clear_local_goods(World& world, BankSettlement& banks, const Consumption& consumption,
                       const Nutrition& nutrition,
                       MarketResults& results, MarketSales& sales, Row region, uint64_t turn,
                       RecordWriter* evidence = nullptr);
}
