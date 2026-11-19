#pragma once
#include "world.hpp"
#include <vector>

namespace coc {
std::vector<Row> process_trader_exits(World& world, Row region, uint64_t turn);
}
