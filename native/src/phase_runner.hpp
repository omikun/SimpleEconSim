#pragma once
#include "world.hpp"

namespace coc {
struct PhaseResult {
    uint32_t iterations = 0;
    uint32_t engine_rebuilds = 0;
    uint64_t records = 0, random_words = 0;
    double seconds = 0;
    double engine_rebuild_seconds = 0;
};
PhaseResult run_phase(World& world, std::string_view name, uint32_t iterations,
                      const std::string& records_path, uint32_t save_interval = 0);
}
