#include "farm_market_view.hpp"
#include <algorithm>
#include <unordered_map>

namespace coc {
FarmMarketView::FarmMarketView(const World& world, const FarmOpening& farms, uint64_t turn) {
    const auto& source = world.source;
    seed_gaps.resize(world.actors.ids.size());
    reserves.resize(world.actors.ids.size(), 1);
    std::unordered_map<uint64_t, Row> by_id;
    std::unordered_map<Row, Row> by_object;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        by_id.emplace(world.actors.ids[actor], actor);
        by_object.emplace(world.actors.objects[actor], actor);
    }
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row tile = world.regions.objects[region];
        Row offset = world.attribute(tile, "seasonal_phase_offset");
        uint64_t phase = (turn + (offset == missing ? 0 : source.integer(offset))) % 10;
        double until = phase == 6 ? 1 : (6 + 10 - phase) % 10;
        if (!until) until = 10;
        Row fixed_reserve = world.attribute(tile, "household_food_reserve_turns");
        if (fixed_reserve != missing)
            for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
                Row actor = world.regions.actor_roster[position];
                reserves[actor] = std::max(0.0, source.numeric(fixed_reserve));
            }
        Row book = world.attribute(tile, "farms");
        if (book == missing) continue;
        Row entries = source.field(world.resolve(book), "items");
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row farm = source.child(source.child(entries, i), 1);
            auto found = by_id.find(source.integer(world.dictionary(farm, "operator_id")));
            if (found == by_id.end()) continue;
            Row actor = found->second;
            if (!world.actors.alive[actor] || world.actors.regions[actor] != region) continue;
            double area = source.numeric(world.dictionary(farm, "area"));
            auto plot = source.string(world.dictionary(farm, "plot_id"));
            bool operable = farms.can_operate(world, actor, region, plot);
            Row crop = world.dictionary_find(farm, "crop");
            bool open_crop = false;
            if (crop != missing && !source.is_null(crop)) {
                Row closed = world.dictionary_find(crop, "closed");
                open_crop = closed == missing || source.nodes[closed].tag == 'f' || source.is_null(closed);
            }
            Row employer = world.dictionary_find(farm, "employer_id");
            bool independent = employer == missing || source.is_null(employer);
            if (fixed_reserve == missing && area > 0 && independent && (open_crop || operable))
                reserves[actor] = until;
            if (!operable || open_crop || !(phase == 8 || phase == 9 || phase == 0 || phase == 1)) continue;
            Row funder = actor;
            Row company = world.attribute(world.actors.objects[actor], "company_owned");
            if (company != missing && !source.is_null(company)) {
                Row object = world.resolve(company), company_row = world.actor_row(object);
                if (company_row != missing && world.actor_output(company_row) == world.commodity_id("food") &&
                    !world.actors.business_closed[company_row]) {
                    auto owner = by_object.find(object);
                    if (owner == by_object.end()) continue;
                    funder = owner->second;
                }
            }
            Row grain = world.dictionary_find(farm, "food_milli");
            double stock = grain == missing ? 0 : source.numeric(grain) / 1000.0;
            seed_gaps[funder] += std::max(0.0, area * 6.0 - stock);
        }
    }
}
}
