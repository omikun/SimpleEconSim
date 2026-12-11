#include "production.hpp"
#include "tool_durability.hpp"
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
        const Row good = world.actor_output(actor);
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
        if (world.actor_work_withheld(actor) || world.actors.employers[actor] != missing) continue;
        const Row good = world.actor_output(actor);
        const std::string_view output = world.commodity_name(good);
        if (output.empty() || output == "food" || output == "gov" || output == "none") continue;
        const Row recipe = recipe_for(world, region, output);
        if (recipe == missing || recipe_flag(world, recipe, "import_only")) continue;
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
        if (output == "wood")
            chance *= tool_durability::ensure_and_efficiency(world, region, actor, true);
        const double draw = random.uniform();
        if (draw >= chance) continue;
        if (input_count > 0) world.actors.inventory[begin + input_good] -= input_count;
        const double terrain = terrain_factor(world, region, output);
        const double tenure = tenure_factor(world, object, output, turn);
        Row mach_n = world.attribute(object, "machinery_level");
        const double mach = (mach_n != missing && !world.source.is_null(mach_n)) ? world.source.numeric(mach_n) : 1.0;
        const double mach_mult = mach > 1.0 ? 1.0 + 0.40 * std::min(3.5, mach - 1.0) : 1.0;
        double steam_bonus = 1.0;
        {
            const uint32_t coal_good = enum_id(world, "coal");
            if (coal_good != missing && coal_good < end - begin && world.actors.inventory[begin + coal_good] >= 1.0) {
                Row ul = world.attribute(world.regions.objects[region], "unlocked_techs");
                bool has_steam = false, has_dynamo = false, has_coking = false, has_bessemer = false, has_kilns = false;
                if (ul != missing && !world.source.is_null(ul)) {
                    Row uobj = world.resolve(ul);
                    Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
                    for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                        Row r = world.resolve(world.source.child(uitems, k));
                        if (world.source.nodes[r].tag != 's') continue;
                        auto ts = world.source.string(r);
                        if (ts == "steam_engines") has_steam = true;
                        else if (ts == "dynamo_electrification") has_dynamo = true;
                        else if (ts == "coal_coking") has_coking = true;
                        else if (ts == "bessemer_steel") has_bessemer = true;
                        else if (ts == "continuous_ceramic_kilns") has_kilns = true;
                    }
                }
                if ((output == "iron" || output == "tools") && (has_bessemer || has_coking)) {
                    world.actors.inventory[begin + coal_good] -= 1.0;
                    steam_bonus = (has_bessemer && mach > 1.01) ? 1.65 : 1.40;
                } else if (output == "porcelain" && has_kilns) {
                    world.actors.inventory[begin + coal_good] -= 1.0;
                    steam_bonus = 1.40;
                } else if ((output == "iron_ore" || output == "coal") && (has_steam || has_dynamo)) {
                    // Steam/electric mine drainage pumping flooded shafts
                    world.actors.inventory[begin + coal_good] -= 1.0;
                    steam_bonus = has_dynamo ? 1.40 : 1.25;
                } else if (mach > 1.01 && output != "coal" && (has_dynamo || has_steam)) {
                    world.actors.inventory[begin + coal_good] -= 1.0;
                    steam_bonus = has_dynamo ? 1.45 : 1.25;
                }
            }
        }
        double blast_bonus = 1.0;
        if (output == "iron_ore" || output == "coal") {
            const uint32_t nit_good = enum_id(world, "nitrates");
            if (nit_good != missing && nit_good < end - begin && world.actors.inventory[begin + nit_good] >= 1.0) {
                Row ul = world.attribute(world.regions.objects[region], "unlocked_techs");
                if (ul != missing && !world.source.is_null(ul)) {
                    Row uobj = world.resolve(ul);
                    Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
                    for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                        Row r = world.resolve(world.source.child(uitems, k));
                        if (world.source.nodes[r].tag == 's' && world.source.string(r) == "gunpowder_blasting") {
                            world.actors.inventory[begin + nit_good] -= 1.0;
                            blast_bonus = 1.40;
                            break;
                        }
                    }
                }
            }
        }
        double units = std::nearbyint(base_output * terrain * tenure * mach_mult * steam_bonus * blast_bonus);
        if (output == "prepared_food" && input_count > 0) units = std::min(units, input_count);
        if (units <= 0) continue;
        world.actors.inventory[output_cell] += units;
        if (output == "wood")
            tool_durability::degrade_logger_on_output(world, region, actor, units);
        histories.set_production(region, good, units);
        evidence << "{\"turn\":" << turn << ",\"kind\":\"independent_production\",\"actor_id\":"
                 << world.actors.ids[actor] << ",\"good\":\"" << output << "\",\"units\":" << units
                 << ",\"draw\":" << draw << ",\"probability\":" << chance
                 << ",\"tenure_multiplier\":" << tenure << "}\n";
    }
}
}
