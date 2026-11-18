#pragma once
#include "world.hpp"

namespace coc {
enum class MarketSamples { None, Volume, VolumeAndPrice };
void record_market_chart_ratio(World& world, Row region, std::string_view good, uint64_t turn, double ratio);
void record_market_metrics(World& world, Row region, std::string_view good, uint64_t turn,
                           int64_t bids, int64_t asks, int64_t sold, double paid,
                           MarketSamples samples = MarketSamples::VolumeAndPrice, int64_t priced_units = -1);
}
