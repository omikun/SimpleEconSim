#pragma once
#include "random.hpp"

namespace coc {
class DiseaseProgression {
public:
    void step_region(World& world, Random& random, Row region, uint64_t turn) const;
};
}
