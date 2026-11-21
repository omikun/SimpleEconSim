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
    void save(World& world) const;
    void set_multiplier(Row actor, double value) { multipliers[actor] = value; }
    double multiplier(Row actor) const { return multipliers.at(actor); }
private:
    std::vector<uint32_t> output_goods, input_goods, input_quantities;
    std::vector<double> multipliers;
    std::vector<uint8_t> consumers;
    std::vector<NonfoodUse> records;
    std::vector<uint32_t> goods;
    std::vector<uint32_t> goods_offsets{0};
    uint32_t food, prepared, government, transport, wood, furniture;
};
}
