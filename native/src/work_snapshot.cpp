#include "work_allocation.hpp"
#include <algorithm>
#include <string>
#include <unordered_map>

namespace coc {
void WorkAllocation::save(World& world) const {
    auto& source = world.source;
    std::unordered_map<uint64_t, Row> actors;
    std::vector<std::vector<Row>> workers(world.actors.ids.size());
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        actors.emplace(world.actors.ids[actor], actor);
        Row employer = world.actors.employers[actor];
        if (employer != missing) workers[employer].push_back(actor);
    }
    for (Row region = 0; region < rows.size(); ++region) {
        if (prepared_turns[region] == UINT64_MAX) continue;
        Row object = world.regions.objects[region];
        std::vector<std::vector<Row>> farms(world.actors.ids.size());
        Row book = world.regions.farm_books[region];
        if (book != missing) {
            for (const auto& [name, operator_row] : farm_operators[region]) {
                if (world.actors.regions[operator_row] == region) farms[operator_row].push_back(name);
            }
            Row keys = source.field(world.resolve(book), "insertion_keys");
            for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
                Row name = source.child(keys, i);
                Row farm = world.dictionary(book, source.string(name));
                for (Row worker : rows[region]) {
                    if (farm_assignments[worker].find(std::string(source.string(name))) != farm_assignments[worker].end()
                            && std::find(farms[worker].begin(), farms[worker].end(), name) == farms[worker].end())
                        farms[worker].push_back(name);
                }
                auto operator_at_work = farm_operators[region].find(name);
                Row operator_row = operator_at_work == farm_operators[region].end() ? missing : operator_at_work->second;
                Row employer_id = world.dictionary(farm, "employer_id");
                if (source.is_null(employer_id)) continue;
                auto employer = actors.find(source.integer(employer_id));
                if (employer == actors.end()) continue;
                for (Row worker : workers[employer->second])
                    if (world.actors.regions[worker] == region && worker != operator_row) farms[worker].push_back(name);
            }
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
