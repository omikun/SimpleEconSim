#include "wealth.hpp"
#include <cmath>
#include <stdexcept>

namespace coc {
Wealth::Wealth(World& world, const BankSettlement& settlement) : banks(settlement) {
    cached.resize(world.actors.ids.size(), std::numeric_limits<double>::quiet_NaN());
    loan_principles.resize(world.actors.ids.size());
    auto& source = world.source;
    Row schema = source.field(source.root, "goods");
    for (uint32_t i = 0; i < source.nodes[schema].count; ++i) {
        Row entry = source.child(schema, i);
        auto id = source.integer(source.field(entry, "value"));
        if (prices.size() <= id) prices.resize(id + 1, 0);
        if (!world.regions.objects.empty()) {
            Row recipe = world.region_recipe(0, id);
            if (recipe != missing)
                prices[id] = source.numeric(world.dictionary(recipe, "price"));
        }
    }
    if (world.regions.objects.empty()) throw std::runtime_error("Cannot value wealth without a region");
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor)
        loan_principles[actor] = banks.loan_principal(world.actors.objects[actor]);
}
void Wealth::append_actor(const World& world, Row actor) {
    if (actor != cached.size()) throw std::runtime_error("Wealth actors must append in slot order");
    cached.push_back(std::numeric_limits<double>::quiet_NaN());
    loan_principles.push_back(banks.loan_principal(world.actors.objects.at(actor)));
}
double Wealth::value(World& world, const BankSettlement& banks, Row actor) {
    if (!std::isnan(cached[actor])) return cached[actor];
    double inventory = 0;
    auto begin = world.actors.inventory_offsets[actor];
    auto count = world.actors.inventory_offsets[actor + 1] - begin;
    for (uint32_t good = 1; good < prices.size() && good < count; ++good) {
        double amount = world.actors.inventory[begin + good];
        if (amount) inventory += amount * prices[good];
    }
    auto bank = world.regions.banks[world.actors.regions[actor]];
    double deposit = banks.deposit_balance(bank, world.actors.objects[actor]);
    cached[actor] = world.actors.cash[actor] + deposit + inventory - loan_principles[actor];
    return cached[actor];
}
void Wealth::clear_region(const World& world, Row region) {
    for (auto position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position)
        cached[world.regions.actor_roster[position]] = std::numeric_limits<double>::quiet_NaN();
}
void Wealth::refresh_loan_principles(const World& world, Row region) {
    for (auto position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        loan_principles[actor] = banks.loan_principal(world.actors.objects[actor]);
    }
}
}
