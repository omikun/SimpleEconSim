#pragma once
#include "crop_production.hpp"
#include "households.hpp"
#include "work_allocation.hpp"

namespace coc {
class Foraging {
public:
    double capacity(const World& world, Row region, uint64_t turn) const;
    double commons_access(const World& world, Row region) const;
    double potential(const World& world, const Nutrition& nutrition, Row actor,
                     Row region, uint64_t turn) const;
    double gather_region(World& world, const Nutrition& nutrition, const Households& households,
                         WorkAllocation& work, CropProduction& crops, Row region, uint64_t turn,
                         RecordWriter& evidence) const;
};
}
