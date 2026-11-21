#include "wealth.hpp"
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace coc {
Wealth::Wealth(World& world) {
    cached.resize(world.actors.ids.size(), std::numeric_limits<double>::quiet_NaN());
    loan_principles.resize(world.actors.ids.size());
    auto& source = world.source;
    Row schema = source.field(source.root, "goods");
    std::unordered_map<std::string, uint32_t> goods;
    for (uint32_t i = 0; i < source.nodes[schema].count; ++i) {
        Row entry = source.child(schema, i);
        auto id = source.integer(source.field(entry, "value"));
        goods.emplace(source.string(source.field(entry, "name")), id);
        if (prices.size() <= id) prices.resize(id + 1, 0);
    }
    if (world.regions.objects.empty()) throw std::runtime_error("Cannot value wealth without a region");
    Row recipes = world.resolve(world.field(world.regions.objects.front(), "recipes"));
    Row entries = source.field(recipes, "items");
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row pair = source.child(entries, i);
        auto good = goods.at(std::string(source.string(source.field(source.child(pair, 0), "name"))));
        prices[good] = source.numeric(world.dictionary(source.child(pair, 1), "price"));
    }
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row loans = source.field(world.resolve(world.field(world.actors.objects[actor], "loans")), "items");
        for (uint32_t i = 0; i < source.nodes[loans].count; ++i)
            loan_principles[actor] += source.numeric(world.field(source.child(loans, i), "principle"));
    }
}
void Wealth::append_actor(const World& world, Row actor) {
    if (actor != cached.size()) throw std::runtime_error("Wealth actors must append in slot order");
    cached.push_back(std::numeric_limits<double>::quiet_NaN());
    Row loans = world.source.field(world.resolve(world.field(world.actors.objects.at(actor), "loans")), "items");
    double principal = 0;
    for (uint32_t i = 0; i < world.source.nodes[loans].count; ++i)
        principal += world.source.numeric(world.field(world.source.child(loans, i), "principle"));
    loan_principles.push_back(principal);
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
        Row loans = world.source.field(world.resolve(world.field(world.actors.objects[actor], "loans")), "items");
        double total = 0;
        for (uint32_t i = 0; i < world.source.nodes[loans].count; ++i)
            total += world.source.numeric(world.field(world.source.child(loans, i), "principle"));
        loan_principles[actor] = total;
    }
}
}
