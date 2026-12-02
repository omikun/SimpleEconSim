#include "work_allocation.hpp"
#include <algorithm>
#include <string>

namespace coc {
void WorkAllocation::save(World& world) const {
    auto& source = world.source;
    for (Row region = 0; region < rows.size(); ++region) {
        if (prepared_turns[region] == UINT64_MAX) continue;
        Row object = world.regions.objects[region];
        std::vector<std::pair<Row, Row>> people;
        for (Row actor : rows[region]) {
            Row activities = world.new_dictionary();
            world.dictionary_put(activities, "engineering", source.add_number(engineering[actor]));
            if (commons_assignment_present[actor])
                world.dictionary_put(activities, "commons", source.add_number(commons_work[actor]));
            if (!withholds_work(world, actor)) {
                for (Row farm : snapshot_farms[actor]) {
                    world.dictionary_put(activities, world.farms.key_names[farm],
                        source.add_number(farm_assignment_hours(actor, farm)));
                }
                for (const auto& fa : farm_assignments[actor]) {
                    if (std::find(snapshot_farms[actor].begin(), snapshot_farms[actor].end(), fa.farm) == snapshot_farms[actor].end()) {
                        world.dictionary_put(activities, world.farms.key_names[fa.farm],
                            source.add_number(fa.hours));
                    }
                }
            }
            if (assign_main[actor]) world.dictionary_put(activities, "main", source.add_number(main_work[actor]));
            Row value = world.new_dictionary();
            world.dictionary_put(value, "available", source.add_number(available[actor]));
            world.dictionary_put(value, "activities", activities);
            world.dictionary_put(value, "used", source.add_number(used[actor]));
            people.emplace_back(source.add_integer(world.actors.ids[actor]), value);
        }
        Row value = world.new_dictionary();
        world.dictionary_put(value, "turn", source.add_integer(prepared_turns[region]));
        world.dictionary_put(value, "people", world.new_dictionary(people));
        world.set_attribute(object, "work_allocations", value);
        world.set_attribute(object, "_food_work_prepared_turn", source.add_integer(prepared_turns[region]));
        world.flush_seasonal_work_orders(region);
    }
}
}
