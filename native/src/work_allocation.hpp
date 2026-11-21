#pragma once
#include "nutrition.hpp"
#include "occupation.hpp"
#include "ordering.hpp"
#include "funds.hpp"
#include <string>
#include <string_view>
#include <unordered_map>

namespace coc {
// One physical work budget per eligible person. The production-off path
// reserves engineering and main-work shares, with zero farm assignments.
class WorkAllocation {
public:
    explicit WorkAllocation(const World& world);
    void append_actor(const World& world, Row actor);
    void prepare(World& world, Funds& funds, const Nutrition& nutrition, const OccupationEntry& occupation,
                 const ActorOrder& order, Row region, uint64_t turn);
    void save(World& world) const;
    double available_hours(Row actor) const { return available[actor]; }
    double engineering_hours(Row actor) const { return engineering[actor]; }
    double main_hours(Row actor) const { return main_work[actor]; }
    double forecast_main_hours(Row actor, uint64_t turn) const;
    double farm_hours(Row region, std::string_view farm_id) const;
    bool withholds_work(const World& world, Row actor) const;
private:
    std::vector<double> birth, founding_age, health, engineering_share, travel, workday;
    std::vector<uint64_t> engineering_turn, arrival_turn;
    std::vector<uint8_t> human, excluded, pollution_withheld, has_primary, food_profession;
    std::vector<double> available, engineering, main_work, used;
    std::vector<std::unordered_map<std::string, double>> farm_assignments;
    std::vector<std::unordered_map<Row, Row>> farm_operators;
    std::unordered_map<uint64_t, Row> actors_by_id;
    std::vector<uint8_t> assign_main;
    std::vector<std::vector<Row>> rows;
    std::vector<Row> actor_regions;
    std::vector<uint64_t> prepared_turns;
    std::vector<uint64_t> saved_allocation_turns;
    std::vector<double> saved_main_work;
};
}
