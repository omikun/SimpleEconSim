#pragma once
#include "farm_opening.hpp"

namespace coc {
// Rebuilt after agriculture opening; indexed by resident actor row.
class FarmMarketView {
public:
    FarmMarketView(const World& world, const FarmOpening& farms, uint64_t turn);
    double seed_gap(Row actor) const { return seed_gaps.at(actor); }
    double reserve_turns(Row actor) const { return reserves.at(actor); }
private:
    std::vector<double> seed_gaps, reserves;
};
}
