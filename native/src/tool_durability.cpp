#include "tool_durability.hpp"
#include <algorithm>
#include <cmath>

namespace coc::tool_durability {
namespace {

constexpr double kLoggerBareEfficiency = 0.35;
constexpr double kFarmerBareEfficiency = 0.45;
constexpr double kLoggerWearPerWood = 0.02;   // 1 tool lasts ~50 wood produced
constexpr double kFarmerWearPerTurn = 0.02;   // 1 tool lasts ~50 farming turns
constexpr double kReorderThreshold = 0.25;    // bid for replacement before breaking

double get_durability(const World& world, Row object) {
    Row node = world.attribute(object, "_tool_durability");
    return (node == missing || world.source.is_null(node)) ? 0.0 : std::max(0.0, world.source.numeric(node));
}

void set_durability(World& world, Row object, double value) {
    world.set_attribute(object, "_tool_durability", world.source.add_number(std::clamp(value, 0.0, 1.0)));
}

bool has_tool_in_inventory(const World& world, Row actor, uint32_t& tools_id_out) {
    const Row tid = world.commodity_id("tools");
    if (tid == missing) return false;
    tools_id_out = uint32_t(tid);
    const Row ib = world.actors.inventory_offsets[actor];
    const Row ie = world.actors.inventory_offsets[actor + 1];
    return (tid < ie - ib) && (world.actors.inventory[ib + tid] >= 1.0);
}

} // namespace

double ensure_and_efficiency(World& world, Row region, Row actor, bool is_logger) {
    if (region == missing || actor == missing) return 1.0;
    if (!world.flag(world.regions.objects.at(region), "era1_2_tech_enabled")) return 1.0;

    Row object = world.actors.objects.at(actor);
    double dur = get_durability(world, object);
    if (dur <= 1e-9) {
        uint32_t tid = 0;
        if (has_tool_in_inventory(world, actor, tid)) {
            const Row cell = world.actors.inventory_offsets[actor] + tid;
            world.actors.inventory[cell] = std::max(0.0, world.actors.inventory[cell] - 1.0);
            world.set_actor_inventory_graph_number(actor, tid, world.actors.inventory[cell]);
            dur = 1.0;
            set_durability(world, object, dur);
        }
    }
    if (dur > 1e-9) return 1.0;
    return is_logger ? kLoggerBareEfficiency : kFarmerBareEfficiency;
}

void degrade_logger_on_output(World& world, Row region, Row actor, double wood_units) {
    if (region == missing || actor == missing || wood_units <= 0.0) return;
    if (!world.flag(world.regions.objects.at(region), "era1_2_tech_enabled")) return;
    Row object = world.actors.objects.at(actor);
    const double dur = get_durability(world, object);
    if (dur <= 1e-9) return;
    set_durability(world, object, std::max(0.0, dur - kLoggerWearPerWood * wood_units));
}

void degrade_farmer_over_time(World& world, Row region, Row actor) {
    if (region == missing || actor == missing) return;
    if (!world.flag(world.regions.objects.at(region), "era1_2_tech_enabled")) return;
    Row object = world.actors.objects.at(actor);
    const double dur = get_durability(world, object);
    if (dur <= 1e-9) return;
    set_durability(world, object, std::max(0.0, dur - kFarmerWearPerTurn));
}

bool needs_tool_purchase(const World& world, Row region, Row actor) {
    if (region == missing || actor == missing) return false;
    if (!world.flag(world.regions.objects.at(region), "era1_2_tech_enabled")) return false;
    const auto out = world.actor_output_name(actor);
    if (out != "wood" && out != "food") return false;
    uint32_t tid = 0;
    if (has_tool_in_inventory(world, actor, tid)) return false; // already holds spare tool
    const double dur = get_durability(world, world.actors.objects.at(actor));
    return dur < kReorderThreshold;
}

} // namespace coc::tool_durability
