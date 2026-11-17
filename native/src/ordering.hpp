#pragma once
#include "random.hpp"

namespace coc {
class ActorOrder {
public:
    explicit ActorOrder(World& world);
    std::vector<Row> rows;
    void shuffle_region(const World& world, Row region, Random& random);
    void save(World& world) const;
private:
    std::vector<Row> references;
};
}
