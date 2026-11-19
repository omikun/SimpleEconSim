#pragma once
#include "core_histories.hpp"
#include "ordering.hpp"
#include "random.hpp"
#include "work_allocation.hpp"

namespace coc {
void produce_independent_goods(World& world, RandomCache& random, const ActorOrder& order,
                               const WorkAllocation& work, CoreHistories& histories,
                               Row region, uint64_t turn, RecordWriter& evidence);
}
