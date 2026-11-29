#pragma once
#include "nutrition.hpp"
#include "occupation.hpp"
#include "ordering.hpp"
#include "funds.hpp"
#include <unordered_map>

namespace coc {
// One physical work budget per eligible person. The production-off path
// reserves engineering and main-work shares, with zero farm assignments.
class WorkAllocation {
public:
    explicit WorkAllocation(const World& world);
    void append_actor(const World& world, Row actor);
    void prepare(World& world, Funds& funds, const Nutrition& nutrition, const OccupationEntry& occupation,
                 const ActorOrder& order, Row region, uint64_t turn, BankSettlement* banks = nullptr);
    double assign_commons(const World& world, Row actor, double requested, uint64_t turn);
    void save(World& world) const;
    double available_hours(Row actor) const { return available[actor]; }
    double engineering_hours(Row actor) const { return engineering[actor]; }
    double main_hours(Row actor) const { return main_work[actor]; }
    double forecast_main_hours(Row actor, uint64_t turn) const;
    double farm_hours(Row farm) const;
    bool withholds_work(const World& world, Row actor) const;
private:
    struct FarmAssignment { Row farm; double hours; };
    std::vector<uint8_t> human, excluded, has_primary, food_profession;
    std::vector<uint8_t> commons_assignment_present;
    std::vector<double> available, engineering, main_work, used, commons_work;
    std::vector<std::vector<FarmAssignment>> farm_assignments;
    std::vector<std::vector<Row>> snapshot_farms;
    std::vector<double> farm_supplied_by_row;
    std::unordered_map<uint64_t, Row> actors_by_id;
    std::vector<uint8_t> assign_main;
    std::vector<std::vector<Row>> rows;
    std::vector<Row> actor_regions;
    std::vector<uint64_t> prepared_turns;
    std::vector<uint64_t> saved_allocation_turns;
    std::vector<double> saved_main_work;
    void add_farm_assignment(Row actor, Row farm, double hours);
    bool has_farm_assignment(Row actor, Row farm) const;
    double farm_assignment_hours(Row actor, Row farm) const;
};
}
