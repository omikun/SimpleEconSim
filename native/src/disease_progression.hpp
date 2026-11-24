#pragma once
#include "random.hpp"

namespace coc {
class Funds;
class CoreHistories;
class DiseaseProgression {
public:
    void step_region(World& world, Random& random, Funds& funds, CoreHistories& histories,
                     Row region, uint64_t turn) const;
};
}
