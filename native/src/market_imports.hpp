#pragma once
#include "market_clearing.hpp"
#include <string_view>

namespace coc {
std::vector<MarketSellOrder> delivered_import_orders(const World& world, Row destination,
                                                      uint32_t good, std::string_view name,
                                                      double reference);
}
