#pragma once
#include "world.hpp"

namespace coc {
struct TurnGroup {
    std::vector<Row> regions;
    Row province = missing;
};
struct TurnSchedule {
    explicit TurnSchedule(const World& world);
    std::vector<TurnGroup> groups;
};
}
