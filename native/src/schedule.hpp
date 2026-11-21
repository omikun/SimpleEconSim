#pragma once
#include "world.hpp"
#include <vector>

namespace coc {
struct RegionRange {
    // Non-owning view; the backing import-time array remains fixed for a run.
    const Row* data = nullptr;
    size_t size = 0;
    const Row* begin() const { return data; }
    const Row* end() const { return size ? data + size : data; }
    bool empty() const { return size == 0; }
    Row front() const { return data[0]; }
};

struct TurnGroup {
    RegionRange regions;
    bool provincial = false;
};
struct TurnSchedule {
    explicit TurnSchedule(const World& world);
    std::vector<TurnGroup> groups;
};
}
