#pragma once
#include "world.hpp"
#include <deque>

namespace coc {
class Water {
public:
    explicit Water(World& world);
    void allocate(uint64_t turn);
    void save(World& world);
    double allocation(Row region, std::string_view plot) const;
private:
    struct Right { uint64_t id, holder; double units; size_t plot; };
    struct Plot { std::string id; double units = 0; };
    struct Region {
        Row object;
        double capacity, rainfall, maintenance, total_rights = 0, available = 0;
        bool seeded;
        std::vector<Right> rights;
        std::vector<size_t> allocation_order;
        std::vector<Plot> plots;
    };
    std::vector<Region> regions;
    uint64_t turn = 0;
    std::deque<uint64_t> recorded_turns;
};
}
