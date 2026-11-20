#pragma once
#include "random.hpp"

namespace coc {
class ActorOrder {
public:
    explicit ActorOrder(World& world);
    std::vector<Row> rows;
    void shuffle_region(const World& world, Row region, Random& random);
    void record_birth(World& world, Row parent, Row newborn_reference);
    std::vector<Row> pending_births(const World& world, Row region) const;
    void save(World& world) const;
private:
    std::vector<Row> references;
    std::vector<std::vector<Row>> births_by_parent;
};
}
