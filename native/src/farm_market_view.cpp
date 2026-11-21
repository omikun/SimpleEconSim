#include "farm_market_view.hpp"
#include <algorithm>

namespace coc {
FarmMarketView::FarmMarketView(const World& world, const FarmOpening& farms, uint64_t turn) {
    const auto& source = world.source;
    seed_gaps.resize(world.actors.ids.size());
    reserves.resize(world.actors.ids.size(), 1);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row tile = world.regions.objects[region];
        uint64_t phase = (turn + world.regions.seasonal_phase_offset[region]) % 10;
        double until = phase == 6 ? 1 : (6 + 10 - phase) % 10;
        if (!until) until = 10;
        Row fixed_reserve = world.attribute(tile, "household_food_reserve_turns");
        if (fixed_reserve != missing)
            for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
                Row actor = world.regions.actor_roster[position];
                reserves[actor] = std::max(0.0, source.numeric(fixed_reserve));
            }
        for (Row farm_row : world.farms.region_rows[region]) {
            Row actor = world.farms.operators[farm_row];
            if (actor == missing) continue;
            if (!world.actors.alive[actor] || world.actors.regions[actor] != region) continue;
            double area = world.farms.area[farm_row];
            const auto& plot = world.farms.plot_ids[farm_row];
            bool operable = farms.can_operate(world, actor, region, plot);
            Row crop = world.farms.crops[farm_row];
            bool open_crop = false;
            if (crop != missing && !source.is_null(crop)) {
                Row closed = world.dictionary_find(crop, "closed");
                open_crop = closed == missing || source.nodes[closed].tag == 'f' || source.is_null(closed);
            }
            bool independent = !world.farms.employer_present[farm_row]
                || world.farms.employer_is_null[farm_row];
            if (fixed_reserve == missing && area > 0 && independent && (open_crop || operable))
                reserves[actor] = until;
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
}
