#pragma once
#include "institution_food.hpp"
#include "schedule.hpp"
#include "wealth.hpp"

namespace coc {
class Charity {
public:
    Charity(World& world, const TurnSchedule& schedule);
    void append_actor(const World& world, Row actor);
    void set_trader(const World& world, Row actor, bool value);
    void collect(World& world, BankSettlement& banks, Wealth& wealth, Nutrition& nutrition,
                 const ActorOrder& order, const InstitutionFood& food, size_t group, uint64_t turn);
    void save(World& world) const;
private:
    struct Institution {
        Row object = missing, agent = missing, bank = missing;
        double threshold, fraction, cash_threshold;
        Row price_cell = missing;
        double corporate_normal, corporate_emergency, wealthy_normal, wealthy_emergency;
        double collected = 0, target = 0;
        uint64_t hungry = 0;
        std::vector<Row> regions;
    };
    std::vector<Institution> institutions;
    std::vector<uint8_t> corporate, eligible;
    std::vector<double> retained;
    std::vector<Row> members, ranked;
};
}
