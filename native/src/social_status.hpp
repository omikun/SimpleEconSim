#pragma once
#include "ordering.hpp"
#include <array>

namespace coc {
class SocialStatus {
public:
    explicit SocialStatus(const World& world);
    void update(const World& world, Row region);
    void mark_trader_exited(Row actor) { flags.at(actor) &= ~Trader; }
    void save(World& world) const;
    Row distribution(World& world, const ActorOrder& order, Row region) const;
    double commons(Row region) const { return commons_access.at(region); }
private:
    enum Class : uint8_t { Lord, Landlord, Industrialist, Artisan, Worker, Serf, Tenant, Dispossessed, Unset };
    enum Flag : uint8_t { Government = 1, Corporation = 2, Trader = 4, HasCompany = 8,
                          HasWorkers = 16, HoldsEnclosed = 32, HoldsFeudal = 64, Evicted = 128 };
    std::vector<uint8_t> flags, classes, lords;
    std::vector<double> commons_access;
    static constexpr std::array<std::string_view, 8> names = {"lord", "landlord", "industrialist", "petty_bourgeois", "proletarian", "serf", "tenant", "dispossessed"};
};
}
