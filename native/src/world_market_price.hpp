#pragma once
#include "market_price.hpp"
#include "world.hpp"
#include <string>

namespace coc {
// One region/commodity price and its persisted paid-price observations.
class WorldMarketPrice {
public:
    WorldMarketPrice(World& world, Row region, std::string_view good);
    double reference() const { return reference_value; }
    double displayed() const { return displayed_value; }
    void record(int64_t turn, double units, double paid);
    double update(int64_t turn, double demand_ratio, double max_affordable_bid = 0.0);
    double decay();
    void save();
private:
    struct Sample { PaidPrice price; Row object; };
    World& world;
    Row region, recipe, good_key, reference_cell, displayed_cell, observation_book, observation_list;
    uint32_t good;
    double reference_value, displayed_value, maximum, input_units, output_units, half_life;
    int64_t window;
    std::string good_name, input_name;
    std::vector<Sample> samples;
    bool dirty_price = false, dirty_samples = false;
    double input_price() const;
};
}
