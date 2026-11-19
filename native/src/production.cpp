#include "production.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
std::string_view enum_name(World& world, Row value) {
    value = world.resolve(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    if (name == missing) return {};
    return world.source.string(name);
}
Row enum_id(World& world, std::string_view name) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row entry = world.source.child(goods, i);
        if (world.source.string(world.source.field(entry, "name")) == name)
            return world.source.integer(world.source.field(entry, "value"));
    }
    return missing;
}
Row recipe_for(World& world, Row region, std::string_view output) {
    Row recipes = world.resolve(world.field(world.regions.objects[region], "recipes"));
    Row entries = world.source.field(recipes, "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        if (enum_name(world, world.source.child(pair, 0)) == output)
            return world.source.child(pair, 1);
    }
    return missing;
}
double terrain_factor(World& world, Row region, std::string_view output) {
    Row terrain = world.resolve(world.field(world.regions.objects[region], "terrain"));
    Row entries = world.source.field(terrain, "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i);
        if (enum_name(world, world.source.child(pair, 0)) == output)
            return world.source.numeric(world.source.child(pair, 1));
    }
    return 1;
}
double recipe_number(World& world, Row recipe, std::string_view key, double fallback = 0) {
    Row value = world.dictionary_find(recipe, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
double tenure_factor(World& world, Row actor, std::string_view output, uint64_t turn) {
    auto current = enum_name(world, world.field(actor, "output"));
    if (current != output) return 1;
    Row switched = world.attribute(actor, "last_career_switch");
    double last = switched == missing || world.source.is_null(switched)
        ? 0 : world.source.numeric(switched);
    return 1 + std::min(.20, .02 * std::max(0.0, double(turn) - last));
}
bool recipe_flag(World& world, Row recipe, std::string_view key) {
    Row value = world.dictionary_find(recipe, key);
    return value != missing && world.source.nodes[value].tag == 't';
}
}

void produce_independent_goods(World& world, RandomCache& random, const ActorOrder& order,
                               const WorkAllocation& work, CoreHistories& histories,
                               Row region, uint64_t turn, RecordWriter& evidence) {
    const auto first = world.regions.actor_offsets[region];
    const auto last = world.regions.actor_offsets[region + 1];
    std::vector<uint32_t> producer_count(64, 0);
    for (auto i = first; i < last; ++i) {
        Row actor = order.rows[i];
        if (!world.actors.alive[actor] || world.flag(world.actors.objects[actor], "is_trader")
                || world.flag(world.actors.objects[actor], "is_government")) continue;
        const auto name = enum_name(world, world.field(world.actors.objects[actor], "output"));
        const Row good = enum_id(world, name);
        if (good != missing && good < producer_count.size()) ++producer_count[good];
    }
    for (auto i = first; i < last; ++i) {
        Row actor = order.rows[i], object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "is_corporation")
                || world.flag(object, "is_government") || world.flag(object, "is_trader")
                || world.flag(object, "is_striking") || world.flag(object, "in_revolt")
                || world.actors.employers[actor] != missing
                || world.flag(object, "military_unit_id")) continue;
        const std::string_view output = enum_name(world, world.field(object, "output"));
        if (output.empty() || output == "food" || output == "gov" || output == "none") continue;
        const Row recipe = recipe_for(world, region, output);
        if (recipe == missing || recipe_flag(world, recipe, "import_only")) continue;
        const uint32_t good = enum_id(world, output);
        if (good == missing) continue;
        const double max_inventory = recipe_number(world, recipe, "maxinv");
        const double base_output = recipe_number(world, recipe, "production");
        const double input_count = recipe_number(world, recipe, "numInput");
        if (max_inventory <= 0 || base_output <= 0) continue;
        const uint32_t begin = world.actors.inventory_offsets[actor];
        const uint32_t end = world.actors.inventory_offsets[actor + 1];
        if (good >= end - begin) continue;
        const uint32_t output_cell = begin + good;
        const double inventory = world.actors.inventory[output_cell];
        if (inventory / max_inventory >= 1) continue;
        Row input_field = world.dictionary_find(recipe, "input");
        uint32_t input_good = missing;
        if (input_count > 0 && input_field != missing && !world.source.is_null(input_field))
            input_good = enum_id(world, enum_name(world, input_field));
        if (input_count > 0 && (input_good == missing || input_good >= end - begin
                || world.actors.inventory[begin + input_good] < input_count)) continue;
        const double work_share = work.main_hours(actor);
        double chance = work_share * std::max(0.0, 1.0 - inventory / max_inventory);
        if (output == "wood" && good < producer_count.size() && producer_count[good] > 0)
            chance *= std::min(1.0, recipe_number(world, recipe, "maxtotalprod")
                    / producer_count[good] / base_output);
        const double draw = random.uniform();
        if (draw >= chance) continue;
        if (input_count > 0) world.actors.inventory[begin + input_good] -= input_count;
        const double terrain = terrain_factor(world, region, output);
        const double tenure = tenure_factor(world, object, output, turn);
        double units = std::nearbyint(base_output * terrain * tenure);
        if (output == "prepared_food" && input_count > 0) units = std::min(units, input_count);
        if (units <= 0) continue;
        world.actors.inventory[output_cell] += units;
        histories.set_production(region, good, units);
        evidence << "{\"turn\":" << turn << ",\"kind\":\"independent_production\",\"actor_id\":"
                 << world.actors.ids[actor] << ",\"good\":\"" << output << "\",\"units\":" << units
                 << ",\"draw\":" << draw << ",\"probability\":" << chance
                 << ",\"tenure_multiplier\":" << tenure << "}\n";
    }
}
}
