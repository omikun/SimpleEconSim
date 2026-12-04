#pragma once
#include "nutrition.hpp"
#include "random.hpp"

namespace coc {
struct NonfoodUse { uint64_t actor; uint32_t good; double before, after; };
class Consumption {
public:
    explicit Consumption(World& world);
    void append_actor(const World& world, Row actor);
    const std::vector<NonfoodUse>& consume_nonfood(World& world, Row actor, RandomCache& random);
    void save(World& world);
    void set_multiplier(Row actor, double value);
    double multiplier(Row actor) const { return world.actors.consumption_multiplier.at(actor); }
private:
    World& world;
    std::vector<uint32_t> output_goods, input_goods, input_quantities;
    std::vector<NonfoodUse> records;
    std::vector<uint32_t> goods;
    std::vector<uint32_t> goods_offsets{0};
    uint32_t food, prepared, government, transport, wood, furniture;
    uint32_t coal = UINT32_MAX, cloth = UINT32_MAX, tools = UINT32_MAX, porcelain = UINT32_MAX;
    uint32_t tea = UINT32_MAX, tobacco = UINT32_MAX, sugar = UINT32_MAX, rum = UINT32_MAX, fine_textiles = UINT32_MAX;
};
}
