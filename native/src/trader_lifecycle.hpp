#pragma once
#include "random.hpp"
#include <vector>

namespace coc {
std::vector<Row> process_trader_exits(World& world, Row region, uint64_t turn);
std::vector<Row> process_trader_conversions(World& world, const std::vector<Row>& actor_order,
                                            Row region, uint64_t turn, size_t living_count,
                                            RandomCache& random);
}
