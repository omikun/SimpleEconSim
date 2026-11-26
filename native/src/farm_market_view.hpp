#pragma once
#include "farm_opening.hpp"

namespace coc {
// Rebuilt after agriculture opening; indexed by resident actor row.
class FarmMarketView {
public:
    FarmMarketView(const World& world, const FarmOpening& farms, uint64_t turn);
    void refresh_region(const World& world, const FarmOpening& farms, Row region, uint64_t turn);
    double seed_gap(Row actor) const { return actor < seed_gaps.size() ? seed_gaps[actor] : 0.0; }
    double reserve_turns(Row actor) const { return actor < reserves.size() ? reserves[actor] : 1.0; }
private:
    std::vector<double> seed_gaps, reserves;
};
}
