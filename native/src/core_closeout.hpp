#pragma once
#include "schedule.hpp"
#include <array>

namespace coc {
// Always-on institutional observations. Disabled FX keeps its quote frozen
// while still appending the original time/rate/reserve samples.
class CoreCloseout {
public:
    CoreCloseout(World& world, const TurnSchedule& schedule);
    void seal_group(World& world, size_t group, uint64_t turn);
    void record_inheritance(Row region, double amount);
    void record_tax(Row region, double amount);
    void advance_world(World& world, uint64_t turn);
private:
    struct Government { Row object, history; std::array<double, 3> pending; };
    struct Desk { Row history, desk, bank, other_currency; };
    std::vector<Government> governments;
    std::vector<Row> group_governments;
    std::vector<Row> region_governments;
    std::vector<Desk> desks;
};
}
