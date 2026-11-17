#pragma once
#include "ordering.hpp"

namespace coc {
// Persistent guardian relationships and compact household member rows. Cash
// remains individually owned; the core profile does not allocate shared meals.
class Households {
public:
    explicit Households(const World& world);
    void rebuild(const World& world, Row region, uint64_t turn);
    void prepare(const World& world, uint64_t turn);
    void save(World& world, const ActorOrder& order) const;
private:
    struct Family { Row leader; uint64_t created; std::vector<Row> members; };
    std::vector<std::vector<Family>> families;
    std::vector<std::vector<Row>> sorted_people;
    std::vector<uint8_t> human, native_child;
    std::vector<double> birth;
    std::vector<Row> parents, parent_objects, grandparents;
    std::vector<Row> group_by_person, leader_to_group;
    std::vector<uint64_t> created_by_leader;
    std::vector<uint8_t> needs_initialization;
    bool child(Row person, uint64_t turn) const;
};
}
