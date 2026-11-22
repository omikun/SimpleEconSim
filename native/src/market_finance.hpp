#pragma once
#include "bank_settlement.hpp"
#include "cash_obligations.hpp"
#include "consumption.hpp"
#include "households.hpp"
#include "ordering.hpp"
#include "trace_writer.hpp"
#include "market_results.hpp"

namespace coc {
class MarketSales;
class WorkAllocation;
// Pre-market loan service, working cash and savings for one region.
void prepare_market_finance(World& world, BankSettlement& banks, const ActorOrder& order,
                            const CashObligations& obligations,
                            const Households& households, const Nutrition& nutrition,
                            const Consumption& consumption, const WorkAllocation& work,
                            Row region, uint64_t turn,
                            double cost_of_living, RecordWriter* evidence = nullptr,
                            MarketResults* results = nullptr, const MarketSales* sales = nullptr);
}
