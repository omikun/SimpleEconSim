#include "work_allocation.hpp"
#include <algorithm>

namespace coc {
WorkAllocation::WorkAllocation(const World& world) {
    auto& source = world.source;
    auto scalar = [&](Row object, std::string_view name, double fallback = 0) {
        Row value = world.attribute(object, name);
        return value == missing || source.is_null(value) ? fallback : source.numeric(value);
    };
    auto clock = [&](Row object, std::string_view name) {
        Row value = world.attribute(object, name);
        return value == missing || source.is_null(value) ? UINT64_MAX : source.integer(value);
    };
    for (Row object : world.regions.objects) workday.push_back(scalar(object, "workday_cap", 8));
    rows.resize(workday.size());
    prepared_turns.resize(workday.size(), UINT64_MAX);
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row object = world.actors.objects[actor];
        human.push_back(world.actors.alive[actor] && !world.flag(object, "is_corporation") && !world.flag(object, "is_government"));
        child.push_back(world.flag(object, "is_native_child"));
        excluded.push_back(world.flag(object, "military_unit_id") || world.flag(object, "in_workhouse"));
        withheld.push_back(world.flag(object, "is_striking") || world.flag(object, "in_revolt"));
        birth.push_back(scalar(object, "birth_round"));
        founding_age.push_back(scalar(object, "founding_age_offset"));
        health.push_back(scalar(object, "health_attrition"));
        engineering_share.push_back(scalar(object, "engineering_work_share"));
        travel.push_back(scalar(object, "subsistence_travel_work", .5));
        engineering_turn.push_back(clock(object, "engineering_work_turn"));
        arrival_turn.push_back(clock(object, "subsistence_arrival_turn"));
        has_primary.push_back(!source.is_null(world.field(object, "primary_livelihood")));
        Row employer = world.actors.employers[actor];
        Row producer = employer == missing ? object : world.actors.objects[employer];
        food_profession.push_back(source.string(source.field(world.field(producer, "output"), "name")) == "food");
        Row pollution = world.attribute(world.regions.objects[world.actors.regions[actor]], "pollution_revolt_ids");
        if (pollution != missing) {
            Row items = source.field(world.resolve(pollution), "items");
            for (uint32_t i = 0; i < source.nodes[items].count; ++i)
                if (source.integer(source.child(items, i)) == world.actors.ids[actor]) withheld.back() = true;
        }
    }
    available.resize(human.size()); engineering.resize(human.size());
    main_work.resize(human.size()); used.resize(human.size()); assign_main.resize(human.size());
    for (Row region = 0; region < rows.size(); ++region)
        rows[region].reserve(world.regions.actor_offsets[region + 1] - world.regions.actor_offsets[region]);
}
void WorkAllocation::prepare(const World& world, const Nutrition& nutrition, const OccupationEntry& occupation,
                              const ActorOrder& order, Row region, uint64_t turn) {
    rows[region].clear();
    prepared_turns[region] = turn;
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i];
        double elapsed = std::max(0.0, turn - birth[actor]);
        double age = child[actor] ? elapsed : birth[actor] < 0 ? turn - birth[actor] : (founding_age[actor] > 0 ? founding_age[actor] : 22) + elapsed;
        if (!human[actor] || excluded[actor] || age < 14) continue;
        double capacity = std::clamp(workday[region] / 8, 0.0, 1.0);
        capacity *= std::max(0.0, 1 - std::min(1.0, health[actor] * .25));
        capacity *= std::max(.5, 1 / (1 + .2 * std::max(0.0, nutrition.hunger(actor))));
        if (arrival_turn[actor] == turn) capacity = std::max(0.0, capacity - travel[actor]);
        available[actor] = capacity;
        engineering[actor] = std::min(std::max(0.0, engineering_turn[actor] == turn ? engineering_share[actor] : 0), capacity);
        bool food = food_profession[actor];
        if (world.actors.employers[actor] == missing && child[actor] && !has_primary[actor] && !occupation.entered_primary(actor)) food = false;
        assign_main[actor] = !food && !withheld[actor];
        main_work[actor] = assign_main[actor] ? std::max(0.0, capacity - engineering[actor]) : 0;
        used[actor] = engineering[actor] + main_work[actor];
        rows[region].push_back(actor);
    }
}
}
