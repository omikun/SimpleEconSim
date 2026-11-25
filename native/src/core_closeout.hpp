#pragma once
#include "schedule.hpp"
#include <array>
#include <unordered_map>

namespace coc {
// Always-on institutional observations. Disabled FX keeps its quote frozen
// while still appending the original time/rate/reserve samples.
class CoreCloseout {
public:
    CoreCloseout(World& world, const TurnSchedule& schedule);
    void refresh(World& world, const TurnSchedule& schedule);
    void seal_unassigned(World& world, uint64_t turn);
    void record_inheritance(Row region, double amount);
    void record_tax(Row government, double amount);
    void advance_world(World& world, uint64_t turn);
private:
    struct Government { Row object, history; std::array<double, 3> pending{}; };
    struct Desk { Row history, desk, bank, other_currency; };
    std::vector<Government> governments;
    std::unordered_map<Row, size_t> government_by_object;
    std::vector<Row> region_governments;
    std::vector<Desk> desks;
};
}
