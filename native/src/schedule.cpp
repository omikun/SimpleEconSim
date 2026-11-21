#include "schedule.hpp"

namespace coc {
TurnSchedule::TurnSchedule(const World& world) {
    const auto& regions = world.regions;
    groups.reserve(regions.turn_group_is_provincial.size());
    for (size_t group_index = 0; group_index < regions.turn_group_is_provincial.size(); ++group_index) {
        TurnGroup group;
        group.provincial = regions.turn_group_is_provincial[group_index];
        const auto begin = regions.turn_group_offsets[group_index];
        const auto end = regions.turn_group_offsets[group_index + 1];
        const Row* data = regions.turn_group_regions.data();
        if (begin) data += begin;
        group.regions = {data, end - begin};
        groups.push_back(std::move(group));
    }
}
}
