#include "production.hpp"
#include "corporate_production.hpp"
#include "production_helpers.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
using namespace production_detail;

void produce_independent_goods(World& world, RandomCache& random, const ActorOrder& order,
                               const WorkAllocation& work, CoreHistories& histories,
                               Row region, uint64_t turn, RecordWriter& evidence) {
    const auto first = world.regions.actor_offsets[region];
    const auto last = world.regions.actor_offsets[region + 1];
    std::vector<uint32_t> producer_count(64, 0);
    for (auto i = first; i < last; ++i) {
        Row actor = order.rows[i];
        if (!world.actors.alive[actor] || world.flag(world.actors.objects[actor], "is_trader")
                || world.flag(world.actors.objects[actor], "is_government")
                || is_nonworking_native_child(world, world.actors.objects[actor], turn)) continue;
        const auto name = enum_name(world, world.field(world.actors.objects[actor], "output"));
        const Row good = enum_id(world, name);
        if (good != missing && good < producer_count.size()) ++producer_count[good];
    }
    for (auto i = first; i < last; ++i) {
        Row actor = order.rows[i], object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "is_government")
                || world.flag(object, "is_trader") || world.flag(object, "business_closed")
                || world.flag(object, "military_unit_id")
                || is_nonworking_native_child(world, object, turn)) continue;
        if (world.flag(object, "is_corporation")) {
            produce_corporation_actor(world, random, work, histories, region, actor,
                                      producer_count, turn, evidence);
            continue;
        }
        if (world.flag(object, "is_striking") || world.flag(object, "in_revolt")
                || world.actors.employers[actor] != missing) continue;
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
