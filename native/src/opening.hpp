#pragma once
#include "world.hpp"

namespace coc {
class Opening {
public:
    explicit Opening(World& world);
    void append_actor(const World& world, Row actor);
    void begin_turn(World& world, const std::vector<uint8_t>* active_regions = nullptr) const;
    void advance(World& world, uint64_t turn);
    void publish_prices(World& world, Row region) const;
    void save(World& world, const std::vector<uint8_t>* active_regions = nullptr) const;
    std::vector<double> costs;
    std::vector<std::pair<Row, double>> dependent_needs;
private:
    struct Prices { double food, wood, furniture, multiplier; };
    std::vector<Prices> prices;
    std::vector<Row> child_rows;
    uint64_t turn = 0;
    double anomaly = 0, climate_cost = 1, yield = 1;
    bool warm = false, cold = false;
};
}
