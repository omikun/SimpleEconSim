#pragma once
#include "world.hpp"
#include "water.hpp"
#include "ordering.hpp"

namespace coc {
class FarmOpening {
public:
    explicit FarmOpening(World& world);
    void settle_succession(World& world, const ActorOrder& order, uint64_t turn,
                           Row region_filter = missing);
    void ensure_operations(World& world, uint64_t turn);
    void initialize(World& world, uint64_t turn, const Water& water);
    void save(World& world);
    bool can_operate(const World& world, Row actor, Row region, std::string_view plot_id) const;
    bool initialized = false;
private:
    void append_actor_state(World& world);
    struct Plot {
        Row object, region;
        std::string id, tenure;
        double fraction;
        uint64_t controller;
        std::vector<uint64_t> tenants;
    };
    struct Farm { Row region, actor; std::string plot; double area, storage; int64_t grain, seed; };
    std::vector<Farm> farms;
    struct Endowment { double before = 0, harvest = 0, pantry = 0, seed = 0, area = 0, private_bridge = 0, ordinary = 0, cycle = 0; };
    std::vector<Endowment> endowments;
    std::vector<uint8_t> preinitialized;
    std::vector<uint8_t> saved;
    uint64_t opening_turn = 0;
    std::vector<Plot> plots;
    std::vector<double> field_access, areas;
    std::vector<uint8_t> human, lord, child;
    std::vector<double> birth, founding_age;
    std::vector<uint32_t> profession;
    std::vector<std::string> assigned;
    std::vector<double> terrain, soil, pollution, shock;
    std::vector<uint8_t> balanced;
    std::vector<uint32_t> phase_offsets;
    uint32_t food;
};
}
