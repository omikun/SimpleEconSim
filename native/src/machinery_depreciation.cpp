#include "machinery_depreciation.hpp"
#include <algorithm>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view name, double fallback) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

void write_number(World& world, Row object, std::string_view name, double value) {
    Row cell = world.attribute(object, name);
    if (cell == missing) {
        world.set_attribute(object, name, world.source.add_number(value));
    } else if (world.source.nodes[cell].tag == 'i') {
        world.source.set_integer(cell, static_cast<int64_t>(value));
    } else {
        world.source.set_number(cell, value);
    }
}
}

void apply_machinery_depreciation(World& world, Row region, uint64_t turn) {
    const auto first = world.regions.actor_offsets[region];
    const auto last = world.regions.actor_offsets[region + 1];
    for (auto position = first; position < last; ++position) {
        auto actor = world.regions.actor_roster[position];
        Row firm = world.actors.objects[actor];
        if (!world.flag(firm, "is_corporation")) continue;
        const double machinery = number(world, firm, "machinery_level", 1);
        if (machinery <= 0) continue;
        const double shift = number(world, firm, "shift_hours", 8);
        const uint64_t interval = shift >= 12 ? 8 : 12;
        if (!turn || turn % interval) continue;
        write_number(world, firm, "machinery_level", std::max(0.0, machinery - 1));
        const double broken = number(world, firm, "broken_machinery", 0);
        write_number(world, firm, "broken_machinery", broken + 1);
    }
}
}
