#pragma once
#include "water.hpp"

namespace coc {
uint32_t crop_phase(const World& world, Row region, uint64_t turn);
double crop_work_productivity(const World& world, Row region, Row producer, uint32_t phase);
double crop_yield_factor(const World& world, const Water& water, Row region, Row producer,
                         std::string_view plot, uint64_t turn);
}
