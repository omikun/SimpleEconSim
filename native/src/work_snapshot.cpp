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
        for (const auto& [name, operator_row] : farm_operators[region]) {
            if (world.actors.regions[operator_row] == region) farms[operator_row].push_back(name);
        }
        for (Row farm : world.farms.region_rows[region]) {
            Row name = world.farms.keys[farm];
            for (Row worker : rows[region]) {
                if (farm_assignments[worker].find(std::string(source.string(name))) != farm_assignments[worker].end()
                        && std::find(farms[worker].begin(), farms[worker].end(), name) == farms[worker].end())
                    farms[worker].push_back(name);
            }
            Row operator_row = world.farms.operators[farm];
            if (!world.farms.employer_present[farm] || world.farms.employer_is_null[farm]) continue;
            Row employer = world.farms.employers[farm];
            if (employer == missing) continue;
            for (Row worker : workers[employer])
                if (world.actors.regions[worker] == region && worker != operator_row) farms[worker].push_back(name);
        }
        std::vector<std::pair<Row, Row>> people;
        for (Row actor : rows[region]) {
            Row activities = world.new_dictionary();
            world.dictionary_put(activities, "engineering", source.add_number(engineering[actor]));
            if (!withholds_work(world, actor)) for (Row farm : farms[actor]) {
                auto found = farm_assignments[actor].find(std::string(source.string(farm)));
                world.dictionary_put(activities, source.string(farm),
                    source.add_number(found == farm_assignments[actor].end() ? 0 : found->second));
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
        if (world.regions.seasonal_work_orders[region] == missing)
            world.set_attribute(object, "seasonal_work_orders", world.new_list({}));
    }
}
}
