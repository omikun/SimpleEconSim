#pragma once
#include "market_clearing.hpp"

namespace coc {
class Funds;

void decide_market_concessions(World& world, Funds& funds, Row region, uint64_t turn);
int64_t filter_market_bids(World& world, Row region, uint32_t commodity, double price, uint64_t turn,
                           std::vector<MarketBuyOrder>& bids);
int64_t charter_export_quantity(World& world, Row region, Row trader, uint32_t commodity,
                               int64_t quantity, uint64_t turn);
}
