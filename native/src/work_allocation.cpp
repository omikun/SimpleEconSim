#include "work_allocation.hpp"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace coc {
namespace {
double work_productivity(const World& world, Row region, Row producer, uint32_t phase) {
    Row buildings = world.attribute(world.regions.objects[region], "buildings");
    if (buildings == missing || world.source.is_null(buildings)) return 1;
    Row items = world.source.field(world.resolve(buildings), "items");
    const uint64_t producer_id = world.actors.ids[producer];
    double result = 1;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row building = world.resolve(world.source.child(items, i));
        Row name_row = world.attribute(building, "name");
        if (name_row == missing || world.source.is_null(name_row)) continue;
        std::string_view name = world.source.string(name_row);
        if (name.size() > 10 && name.substr(name.size() - 10) == "_prototype")
            name = name.substr(0, name.size() - 10);
        const bool boosts = name == "seed_drills" ? phase < 6 :
                            name == "mechanized_harvesting" ? phase < 8 : false;
        if (!boosts) continue;
        Row owner = world.attribute(building, "private_owner_id");
        if (owner != missing && !world.source.is_null(owner)
                && world.source.integer(owner) != producer_id) continue;
        Row bonuses = world.attribute(building, "production_bonuses");
        if (bonuses == missing || world.source.is_null(bonuses)) continue;
        Row bonus_items = world.source.field(world.resolve(bonuses), "items");
        for (uint32_t j = 0; j < world.source.nodes[bonus_items].count; ++j) {
            Row entry = world.source.child(bonus_items, j);
            Row good = world.source.child(entry, 0);
            if (world.source.nodes[good].tag != 'o') continue;
            Row good_name = world.attribute(world.resolve(good), "name");
            if (good_name != missing && world.source.string(good_name) == "food")
                result *= std::max(1.0, world.source.numeric(world.source.child(entry, 1)));
        }
    }
    return result;
}
}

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
        actors_by_id.emplace(world.actors.ids[actor], actor);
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
    farm_assignments.resize(human.size());
    for (Row region = 0; region < rows.size(); ++region)
        rows[region].reserve(world.regions.actor_offsets[region + 1] - world.regions.actor_offsets[region]);
}
void WorkAllocation::prepare(const World& world, const Nutrition& nutrition, const OccupationEntry& occupation,
                              const ActorOrder& order, Row region, uint64_t turn) {
    rows[region].clear();
    prepared_turns[region] = turn;
    std::vector<Row> eligible;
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
        farm_assignments[actor].clear();
        assign_main[actor] = 0;
        main_work[actor] = 0;
        used[actor] = engineering[actor];
        rows[region].push_back(actor);
        eligible.push_back(actor);
    }

    // Match Python's work_allocation.finish ordering: farm operations are
    // offered to people by stable actor ID before residual hours become
    // ordinary profession work. Farm keys retain their graph insertion order.
    std::sort(eligible.begin(), eligible.end(), [&](Row a, Row b) {
        return world.actors.ids[a] < world.actors.ids[b];
    });
    struct FarmNeed { Row key; Row operator_row; Row employer_row; double requested; double supplied = 0; };
    std::vector<FarmNeed> needs;
    Row region_object = world.regions.objects[region];
    Row book = world.attribute(region_object, "farms");
    if (book != missing && world.production_enabled) {
        Row keys = world.source.field(world.resolve(book), "insertion_keys");
        uint64_t phase_offset = 0;
        Row offset = world.attribute(region_object, "seasonal_phase_offset");
        if (offset != missing && !world.source.is_null(offset))
            phase_offset = world.source.integer(offset);
        const uint32_t phase = uint32_t((turn + phase_offset) % 10);
        const double work_per_area = phase < 2 ? .5 : phase >= 6 && phase < 8 ? .75
                                    : phase >= 2 && phase < 6 ? .5 : 0;
        for (uint32_t i = 0; i < world.source.nodes[keys].count; ++i) {
            Row key = world.source.child(keys, i);
            Row farm = world.dictionary(book, world.source.string(key));
            Row crop = world.dictionary_find(farm, "crop");
            if (crop == missing || world.source.is_null(crop) || !work_per_area) continue;
            Row closed = world.dictionary_find(crop, "closed");
            if (closed != missing && world.source.nodes[closed].tag == 't') continue;
            Row area = world.dictionary_find(crop, "planted_area");
            if (area == missing) continue;
            auto op = actors_by_id.find(world.source.integer(world.dictionary(farm, "operator_id")));
            if (op == actors_by_id.end()) continue;
            Row operator_row = op->second;
            Row employer_row = missing;
            Row employer_id = world.dictionary_find(farm, "employer_id");
            if (employer_id != missing && !world.source.is_null(employer_id)) {
                auto employer = actors_by_id.find(world.source.integer(employer_id));
                if (employer != actors_by_id.end()) employer_row = employer->second;
            }
            const Row producer = employer_row == missing ? operator_row : employer_row;
            needs.push_back({key, operator_row, employer_row,
                             world.source.numeric(area) * work_per_area
                                / work_productivity(world, region, producer, phase)});
        }
    }
    for (Row actor : eligible) {
        if (withheld[actor]) continue;
        for (auto& farm : needs) {
            const bool operates = farm.operator_row == actor ||
                (farm.employer_row != missing && world.actors.employers[actor] == farm.employer_row);
            if (!operates || farm.supplied >= farm.requested) continue;
            const double supply = std::min(farm.requested - farm.supplied,
                                           std::max(0.0, available[actor] - used[actor]));
            if (supply <= 0) continue;
            farm.supplied += supply;
            used[actor] += supply;
            farm_assignments[actor][farm.key] += supply;
        }
    }
    for (Row actor : eligible) {
        bool food = food_profession[actor];
        if (world.actors.employers[actor] == missing && child[actor] && !has_primary[actor]
                && !occupation.entered_primary(actor)) food = false;
        assign_main[actor] = !food && !withheld[actor];
        main_work[actor] = assign_main[actor]
            ? std::max(0.0, available[actor] - used[actor]) : 0;
        used[actor] += main_work[actor];
    }
}
}
