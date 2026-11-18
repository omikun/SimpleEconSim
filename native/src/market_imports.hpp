#pragma once
#include "market_clearing.hpp"
#include <string_view>

namespace coc {
class ActorOrder;
std::vector<double> in_transit_inventory(const World& world, Row region);
std::vector<MarketSellOrder> delivered_import_orders(const World& world, const ActorOrder& order, Row destination,
                                                      uint32_t good, std::string_view name,
                                                      double reference);
}
