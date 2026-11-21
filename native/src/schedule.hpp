#pragma once
#include "world.hpp"

namespace coc {
struct TurnGroup {
    std::vector<Row> regions;
    bool provincial = false;
};
struct TurnSchedule {
    explicit TurnSchedule(const World& world);
    std::vector<TurnGroup> groups;
};
}
