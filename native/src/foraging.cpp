#include "foraging.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>

namespace coc {
namespace {
constexpr double forage_yield = 8.0;

double optional_number(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

double commons_access(const World& world, Row region) {
    if (world.regions.wilderness[region]) return 1;
    Row tenure = world.field(world.regions.objects[region], "tenure");
    if (tenure == missing || world.source.is_null(tenure)) return 0;
    Row plots = world.field(world.resolve(tenure), "plots");
    if (plots == missing || world.source.is_null(plots)) return 1;
    Row items = world.source.field(world.resolve(plots), "items");
    if (world.source.nodes[items].count == 0) return 1;
    double access = 0;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row plot = world.resolve(world.source.child(items, i));
        const double fraction = world.source.numeric(world.field(plot, "fraction"));
        Row status = world.field(plot, "tenure");
        if (status == missing || world.source.is_null(status)) continue;
        Row name = world.source.field(world.resolve(status), "name");
        if (name == missing) continue;
        const auto value = world.source.string(name);
        if (value == "FEUDAL" || value == "COMMONS") access += fraction;
        else if (value == "LEASEHOLD") access += fraction * .5;
    }
    return std::clamp(access, 0.0, 1.0);
}

std::unordered_map<uint64_t, bool> access_rights(const World& world, Row region) {
    std::unordered_map<uint64_t, bool> usable_by_person;
    Row rights = world.attribute(world.regions.objects[region], "access_rights");
    if (rights == missing || world.source.is_null(rights)) return usable_by_person;
    Row entries = world.source.field(world.resolve(rights), "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        const uint64_t person = world.source.integer(world.source.child(pair, 0));
        Row person_rights = world.source.child(pair, 1);
        Row rights_items = world.source.field(world.resolve(person_rights), "items");
        bool usable = world.source.nodes[rights_items].count == 0;
        for (uint32_t j = 0; j < world.source.nodes[rights_items].count && !usable; ++j) {
            Row right = world.resolve(world.source.child(rights_items, j));
            Row resource = world.field(right, "resource");
            Row share = world.field(right, "usable_share");
            usable = resource != missing && world.source.string(resource) == "commons_food" &&
                     share != missing && world.source.numeric(share) > 0;
        }
        usable_by_person.emplace(person, usable);
    }
    return usable_by_person;
}

bool can_forage(const World& world, Row actor, uint64_t turn, double access,
                const std::unordered_map<uint64_t, bool>& rights) {
    auto right = rights.find(world.actors.ids[actor]);
    if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole) ||
        world.has_actor_role(actor, GovernmentRole) || (right != rights.end() && !right->second) ||
        world.flag(world.actors.objects[actor], "in_workhouse") || world.actors.military[actor] || access <= 0)
        return false;
    const double born = world.actors.birth_round[actor];
    const double elapsed = std::max(0.0, double(turn) - born);
    const double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
        : born < 0 ? double(turn) - born
        : (world.actors.founding_age_offset[actor] > 0 ? world.actors.founding_age_offset[actor] : 22) + elapsed;
    return age >= 14;
}
}

double Foraging::capacity(const World& world, Row region, uint64_t turn) const {
    const double access = commons_access(world, region);
    const uint64_t phase = (turn + world.regions.seasonal_phase_offset[region]) % 10;
    const double seasonal = std::max(.4, .8 + .2 * std::sin(2 * std::acos(-1.0) * phase / 10.0));
    const double background = world.regions.wilderness[region]
        ? std::max(0.0, optional_number(world, world.regions.objects[region], "wilderness_pop")) * 4.0 : 0.0;
    return std::max(0.0, optional_number(world, world.regions.objects[region], "commons_capacity")
        - background) * access * seasonal;
}

double Foraging::commons_access(const World& world, Row region) const {
    return ::coc::commons_access(world, region);
}

double Foraging::potential(const World& world, const Nutrition& nutrition, Row actor,
                           Row region, uint64_t turn) const {
    const double access = commons_access(world, region);
    const auto rights = access_rights(world, region);
    if (!can_forage(world, actor, turn, access, rights)) return 0;
    size_t users = 0;
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        const Row candidate = world.regions.actor_roster[position];
        users += can_forage(world, candidate, turn, access, rights);
    }
    return std::min({nutrition.basic(actor), capacity(world, region, turn) / std::max<size_t>(1, users), forage_yield});
}

double Foraging::gather_region(World& world, const Nutrition& nutrition, const Households& households,
                               WorkAllocation& work, CropProduction& crops, Row region, uint64_t turn,
                               RecordWriter& evidence) const {
    Row tile = world.regions.objects[region];
    Row previous_turn = world.attribute(tile, "_commons_food_turn");
    if (previous_turn != missing && !world.source.is_null(previous_turn) &&
        world.source.integer(previous_turn) == turn)
        return optional_number(world, tile, "food_foraged_this_turn");
    world.set_attribute(tile, "_commons_food_turn", world.source.add_integer(turn));
    world.set_attribute(tile, "food_foraged_this_turn", world.source.add_number(0));
    if (world.flag(tile, "is_ocean") || optional_number(world, tile, "elevation") < 0) return 0;

    const double access = commons_access(world, region);
    const auto rights = access_rights(world, region);
    std::vector<Row> eligible;
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (can_forage(world, actor, turn, access, rights)) eligible.push_back(actor);
    }
    const uint64_t phase = (turn + world.regions.seasonal_phase_offset[region]) % 10;
    const double seasonal = std::max(.4, .8 + .2 * std::sin(2 * std::acos(-1.0) * phase / 10.0));
    const double base_capacity = std::max(0.0, optional_number(world, tile, "commons_capacity"));
    const double background = world.regions.wilderness[region]
        ? std::max(0.0, optional_number(world, tile, "wilderness_pop")) * 4.0 : 0.0;
    const double capacity = std::max(0.0, base_capacity - background) * access * seasonal;
    const double maximum_stock = base_capacity * 2;
    double stock = std::min(maximum_stock,
        std::max(0.0, optional_number(world, tile, "commons_food_stock")) + capacity);

    std::vector<Row> buyers;
    for (Row actor : eligible)
        if (households.buyer(world, actor)) buyers.push_back(actor);
    std::stable_sort(buyers.begin(), buyers.end(), [&](Row left, Row right) {
        const double left_energy = nutrition.reserve(left), right_energy = nutrition.reserve(right);
        return left_energy != right_energy ? left_energy < right_energy
                                           : world.actors.ids[left] < world.actors.ids[right];
    });

    double total = 0;
    for (Row actor : buyers) {
        const double need = households.demand(world, nutrition, actor, 0).meal_gap;
        const double stock_before = stock;
        const double requested_work = std::min(need, stock) / forage_yield;
        const double assigned = work.assign_commons(world, actor, requested_work, turn);
        const double units = std::min(stock, std::nearbyint(assigned * forage_yield * 1000.0) / 1000.0);
        if (units <= 0) continue;
        const double created = crops.create_commons_food(world, region, turn, actor, units, assigned, capacity);
        if (created <= 0) continue;
        stock -= created;
        total += created;
        Row person = world.actors.objects[actor];
        world.set_attribute(person, "food_foraged", world.source.add_number(
            optional_number(world, person, "food_foraged") + created));
        world.set_attribute(person, "last_forage_turn", world.source.add_integer(turn));
        world.set_attribute(person, "temporary_work_share", world.source.add_number(assigned));
        evidence << "{\"turn\":" << turn << ",\"kind\":\"commons_foraging\",\"actor_id\":"
                 << world.actors.ids[actor] << ",\"units\":" << created << ",\"work\":"
                 << assigned << ",\"stock_before\":" << stock_before << "}\n";
    }
    const double saved_stock = std::max(0.0, std::nearbyint(stock * 1000.0) / 1000.0);
    world.set_attribute(tile, "commons_food_stock", world.source.add_number(saved_stock));
    world.set_attribute(tile, "food_foraged_this_turn", world.source.add_number(total));
    return total;
}
}
