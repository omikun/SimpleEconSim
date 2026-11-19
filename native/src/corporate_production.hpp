#pragma once
#include "core_histories.hpp"
#include "ordering.hpp"
#include "random.hpp"
#include "work_allocation.hpp"

namespace coc {
void produce_corporation_actor(World& world, RandomCache& random, const WorkAllocation& work,
                               CoreHistories& histories, Row region, Row firm,
                               const std::vector<uint32_t>& producer_count,
                               uint64_t turn, RecordWriter& evidence);
}
