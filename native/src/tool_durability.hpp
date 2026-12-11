#pragma once
#include "world.hpp"

namespace coc::tool_durability {

// Ensures the actor has an active tool equipped (auto-consuming 1 unit of
// "tools" from inventory when _tool_durability <= 0). Returns the actor's
// efficiency multiplier:
//   - Loggers ("wood"): 0.35x without tools, 1.00x with tools.
//   - Farmers ("food"): 0.45x without tools, 1.00x with tools.
// Always returns 1.0 when era1_2_tech_enabled is false (preserving T12 parity).
double ensure_and_efficiency(World& world, Row region, Row actor, bool is_logger);

// Degrades an equipped logger tool per unit of wood produced (0.02/unit -> ~50 wood/tool).
void degrade_logger_on_output(World& world, Row region, Row actor, double wood_units);

// Degrades an equipped farmer tool slowly over time (0.02/turn -> ~50 turns/tool).
void degrade_farmer_over_time(World& world, Row region, Row actor);

// True if this logger or farmer needs to bid for a replacement tool on the local market.
bool needs_tool_purchase(const World& world, Row region, Row actor);

} // namespace coc::tool_durability
