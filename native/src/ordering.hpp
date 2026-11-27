#pragma once
#include "random.hpp"

namespace coc {
class ActorOrder {
private:
    World& world;
public:
    explicit ActorOrder(World& world);
    std::vector<Row> rows;
    std::vector<std::vector<Row>> traders_by_region;
    bool is_trader(Row actor) const { return world.has_actor_role(actor, TraderRole); }
    Row position(Row actor) const { return position_by_actor.at(actor); }
    void refresh_roster(World& world);
    void refresh_traders(const World& world, Row region);
    std::vector<Row> rebuild_roster_from_births(World& world);
    void shuffle_region(const World& world, Row region, Random& random);
    void record_birth(World& world, Row parent, Row newborn_reference);
    void record_appended(World& world, Row region, Row actor_reference);
    std::vector<Row> pending_births(const World& world, Row region) const;
    void save(World& world) const;
private:
    std::vector<Row> references;
    std::vector<Row> position_by_actor;
    std::vector<std::vector<Row>> births_by_parent;
    std::vector<std::vector<Row>> appended_by_region;
};
}
