#pragma once
#include "random.hpp"

namespace coc {
class ActorOrder {
public:
    explicit ActorOrder(World& world);
    std::vector<Row> rows;
    std::vector<std::vector<Row>> traders_by_region;
    bool is_trader(Row actor) const { return trader_slot.at(actor); }
    void set_trader(Row actor, bool value) { trader_slot.at(actor) = value; }
    Row position(Row actor) const { return position_by_actor.at(actor); }
    void refresh_roster(World& world);
    void shuffle_region(const World& world, Row region, Random& random);
    void record_birth(World& world, Row parent, Row newborn_reference);
    std::vector<Row> pending_births(const World& world, Row region) const;
    void save(World& world) const;
private:
    std::vector<Row> references;
    std::vector<Row> position_by_actor;
    std::vector<uint8_t> trader_slot;
    std::vector<std::vector<Row>> births_by_parent;
};
}
