#pragma once
#include "world.hpp"

namespace coc {
void record_market_metrics(World& world, Row region, std::string_view good, uint64_t turn,
                           int64_t bids, int64_t asks, int64_t sold, double paid,
                           bool record_trade = true, int64_t priced_units = -1);
}
