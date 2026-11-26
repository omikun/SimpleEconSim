#pragma once
#include "ordering.hpp"
#include "nutrition.hpp"

namespace coc {
struct HouseholdDemand {
    double meal_gap, target, reserve_turns, desired, ordinary, available;
    bool dependent_order;
};
// Persistent guardian relationships and compact household member rows. Cash
// remains individually owned; the core profile does not allocate shared meals.
class Households {
public:
    explicit Households(const World& world);
    void append_actor(const World& world, Row actor);
    void relocate_actor(const World& world, Row actor, Row source, Row destination);
    void rebuild(const World& world, Row region, uint64_t turn);
    void prepare(const World& world, uint64_t turn);
    void allocate(World& world, const Nutrition& nutrition, Row region) const;
    void record_birth(const World& world, Row region, Row parent, Row newborn_reference);
    std::vector<std::pair<Row, Row>> newborn_entries(Row region) const;
    void save(World& world, const ActorOrder& order) const;
    HouseholdDemand demand(const World& world, const Nutrition& nutrition,
                           Row person, double reserve_turns) const;
    bool buyer(const World& world, Row person) const;
    std::vector<Row> buyers(Row region) const;
    const std::vector<Row>& family_members(const World& world, Row person) const;
    double storage_food_need(const World& world, const Nutrition& nutrition, Row person, uint64_t turn) const;
private:
    struct Family { Row leader; uint64_t created; std::vector<Row> members; };
    struct Newborn {
        Row parent, reference;
        Row guardian = missing;
        uint64_t id = 0, birth_round = 0;
        double calorie_need_kcal = 0;
        bool calorie_need_present = false;
    };
    std::vector<std::vector<Family>> families;
    std::vector<std::vector<Newborn>> newborns;
    std::vector<std::vector<Row>> sorted_people;
    std::vector<uint8_t> human;
    std::vector<Row> group_by_person, leader_to_group;
    std::vector<uint64_t> created_by_leader;
    std::vector<uint64_t> last_household_id;
    std::vector<uint8_t> needs_initialization;
    bool child(const World& world, Row person, uint64_t turn) const;
};
}
