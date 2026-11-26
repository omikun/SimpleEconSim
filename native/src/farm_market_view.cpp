#include "farm_market_view.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
FarmMarketView::FarmMarketView(const World& world, const FarmOpening& farms, uint64_t turn) {
    seed_gaps.resize(world.actors.ids.size());
    reserves.resize(world.actors.ids.size(), 1);
    for (Row region = 0; region < world.regions.objects.size(); ++region)
        refresh_region(world, farms, region, turn);
}

void FarmMarketView::refresh_region(const World& world, const FarmOpening& farms, Row region, uint64_t turn) {
    const auto& source = world.source;
    if (seed_gaps.size() < world.actors.ids.size()) {
        seed_gaps.resize(world.actors.ids.size(), 0.0);
        reserves.resize(world.actors.ids.size(), 1.0);
    }
    Row tile = world.regions.objects[region];
    uint64_t phase = (turn + world.regions.seasonal_phase_offset[region]) % 10;
    double until = phase == 6 ? 1 : (6 + 10 - phase) % 10;
    if (!until) until = 10;
    Row fixed_reserve = world.attribute(tile, "household_food_reserve_turns");
    const double base_reserve = fixed_reserve != missing ? std::max(0.0, source.numeric(fixed_reserve)) : 1.0;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        seed_gaps[actor] = 0.0;
        reserves[actor] = base_reserve;
    }
    double farmer_reserve = until;
    if (world.flag(tile, "price_elastic_food_reserve")) {
        const double food_price = world.regions.food_price[region];
        if (food_price >= 1.5)
            farmer_reserve = std::max(1.0, until / std::sqrt(food_price));
    }
    for (Row farm_row : world.farms.region_rows[region]) {
        Row actor = world.farms.operators[farm_row];
        if (actor == missing) continue;
        if (!world.actors.alive[actor] || world.actors.regions[actor] != region) continue;
        double area = world.farms.area[farm_row];
        const auto& plot = world.farms.plot_ids[farm_row];
        bool operable = farms.can_operate(world, actor, region, plot);
        bool open_crop = world.farms.crop_present[farm_row] && !world.farms.crop_closed[farm_row];
        bool independent = !world.farms.employer_present[farm_row]
            || world.farms.employer_is_null[farm_row];
        if (fixed_reserve == missing && area > 0 && independent && (open_crop || operable))
            reserves[actor] = farmer_reserve;
        if (!operable || open_crop || !(phase == 8 || phase == 9 || phase == 0 || phase == 1)) continue;
        Row funder = actor;
        const Row company = world.actors.company_owner_slots[actor];
        if (company != missing && world.actor_output(company) == world.commodity_id("food") &&
            !world.actors.business_closed[company]) {
            funder = company;
        }
        double stock = world.farms.food_milli[farm_row] / 1000.0;
        seed_gaps[funder] += std::max(0.0, area * 6.0 - stock);
    }
}
}
