#include "work_allocation.hpp"
#include <algorithm>
#include <string>

namespace coc {
void WorkAllocation::save(World& world) const {
    auto& source = world.source;
    std::vector<std::vector<Row>> workers(world.actors.ids.size());
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row employer = world.actors.employers[actor];
        if (employer != missing) workers[employer].push_back(actor);
    }
    for (Row region = 0; region < rows.size(); ++region) {
        if (prepared_turns[region] == UINT64_MAX) continue;
        Row object = world.regions.objects[region];
        std::vector<std::vector<Row>> farms(world.actors.ids.size());
        for (Row farm : world.farms.region_rows[region]) {
            const Row operator_row = world.farms.operators[farm];
            if (operator_row != missing && world.actors.regions[operator_row] == region)
                farms[operator_row].push_back(farm);
        }
        for (Row farm : world.farms.region_rows[region]) {
            for (Row worker : rows[region]) {
                if (has_farm_assignment(worker, farm)
                        && std::find(farms[worker].begin(), farms[worker].end(), farm) == farms[worker].end())
                    farms[worker].push_back(farm);
            }
            Row operator_row = world.farms.operators[farm];
            if (!world.farms.employer_present[farm] || world.farms.employer_is_null[farm]) continue;
            Row employer = world.farms.employers[farm];
            if (employer == missing) continue;
            for (Row worker : workers[employer])
                if (world.actors.regions[worker] == region && worker != operator_row) farms[worker].push_back(farm);
        }
        std::vector<std::pair<Row, Row>> people;
        for (Row actor : rows[region]) {
            Row activities = world.new_dictionary();
            world.dictionary_put(activities, "engineering", source.add_number(engineering[actor]));
            if (commons_assignment_present[actor])
                world.dictionary_put(activities, "commons", source.add_number(commons_work[actor]));
            if (!withholds_work(world, actor)) for (Row farm : farms[actor]) {
                world.dictionary_put(activities, world.farms.key_names[farm],
                    source.add_number(farm_assignment_hours(actor, farm)));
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
