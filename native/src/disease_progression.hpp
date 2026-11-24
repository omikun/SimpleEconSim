#pragma once
#include "random.hpp"

namespace coc {
class Funds;
class CoreHistories;
class ActorOrder;
class DiseaseProgression {
public:
    void step_region(World& world, Random& random, Funds& funds, CoreHistories& histories,
                     const ActorOrder& order, Row region, uint64_t turn) const;
};
}
