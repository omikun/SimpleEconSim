#pragma once
#include "ordering.hpp"
#include <array>

namespace coc {
class SocialStatus {
public:
    explicit SocialStatus(const World& world);
    void update(World& world, Row region);
    void save(World& world) const;
    Row distribution(World& world, const ActorOrder& order, Row region) const;
    std::string_view update_newborn(World& world, Row region, Row newborn) const;
    double commons(Row region) const { return commons_access.at(region); }
private:
    std::vector<double> commons_access;
    ActorSocialClass classify(const World& world, Row region, Row person, double cash) const;
};
}
