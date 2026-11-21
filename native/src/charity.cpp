#include "charity.hpp"
#include <algorithm>
#include <stdexcept>

namespace coc {
Charity::Charity(World& world, const TurnSchedule& schedule) {
    auto& source = world.source;
    for (const auto& group : schedule.groups) {
        Institution institution{};
        institution.regions = group.regions;
        if (!group.regions.empty()) {
            Row region = world.regions.objects[group.regions.front()];
            institution.bank = world.regions.banks[group.regions.front()];
            Row value = world.field(world.field(region, "_institutions"), "charity");
            if (!source.is_null(value) && institution.bank != missing) {
                institution.object = world.resolve(value);
                institution.agent = world.resolve(world.field(value, "agent"));
                auto read = [&](std::string_view key) { return source.numeric(world.field(value, key)); };
                institution.threshold = read("wealth_donation_threshold");
                institution.fraction = read("wealthy_fraction");
                institution.cash_threshold = read("low_cash_threshold_multiplier");
                institution.corporate_normal = read("corp_donate_normal_pct");
                institution.corporate_emergency = read("corp_donate_emergency_pct");
                institution.wealthy_normal = read("wealthy_donate_normal_pct");
                institution.wealthy_emergency = read("wealthy_donate_emergency_pct");
                Row log = world.field(value, "log");
                institution.collected = source.numeric(world.dictionary(log, "donations_collected"));
                Row recipes = source.field(world.resolve(world.field(value, "recipes")), "items");
                for (uint32_t i = 0; i < source.nodes[recipes].count; ++i) {
                    Row entry = source.child(recipes, i);
                    if (source.string(source.field(source.child(entry, 0), "name")) == "food")
                        institution.price_cell = world.dictionary(source.child(entry, 1), "price");
                }
            }
        }
        institutions.push_back(institution);
    }
    for (Row actor : world.actors.objects) {
        corporate.push_back(world.flag(actor, "is_corporation"));
        eligible.push_back(!corporate.back() && !world.flag(actor, "is_trader") && !world.flag(actor, "is_government") && world.flag(actor, "alive"));
        Row value = world.attribute(actor, "retained_earnings");
        retained.push_back(value == missing ? 0 : source.numeric(value));
    }
    members.reserve(world.actors.ids.size());
    ranked.reserve(world.actors.ids.size());
}
void Charity::append_actor(const World& world, Row actor) {
    if (actor != corporate.size()) throw std::runtime_error("Charity actors must append in slot order");
    Row object = world.actors.objects.at(actor);
    corporate.push_back(world.flag(object, "is_corporation"));
    eligible.push_back(!corporate.back() && !world.flag(object, "is_trader")
        && !world.flag(object, "is_government") && world.flag(object, "alive"));
    Row earnings = world.attribute(object, "retained_earnings");
    retained.push_back(earnings == missing ? 0 : world.source.numeric(earnings));
}
void Charity::set_trader(const World& world, Row actor, bool value) {
    eligible.at(actor) = !corporate.at(actor) && !value
        && !world.flag(world.actors.objects.at(actor), "is_government")
        && world.actors.alive.at(actor);
}
void Charity::collect(World& world, BankSettlement& banks, Wealth& wealth, Nutrition& nutrition,
                       const ActorOrder& order, const InstitutionFood& food, size_t group, uint64_t turn) {
    auto& institution = institutions.at(group);
    if (institution.object == missing) return;
    members.clear(); ranked.clear();
    institution.hungry = 0;
    for (Row region : institution.regions) {
        for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
            Row actor = order.rows[i];
            members.push_back(actor);
            if (world.actors.alive[actor] && !corporate[actor] && nutrition.hunger(actor) > 0) ++institution.hungry;
        }
    }
    double liquid = banks.liquid_cash(world, institution.bank, institution.agent) + banks.deposit_balance(institution.bank, institution.agent);
    double price = institution.price_cell == missing ? 1 : world.source.numeric(institution.price_cell);
    bool emergency = liquid < price * institution.cash_threshold;
    institution.target = std::max<uint64_t>(1, institution.hungry / 3) * 1.5;
    world.set_attribute(institution.object, "_food_target", world.source.add_number(institution.target));
    if (food.charitable_stock(institution.regions) + liquid / price >= institution.target) return;
    double donated = 0;
    auto transfer = [&](Row actor, double amount) {
        world.actors.cash[actor] -= amount;
        world.actors.cash_floating[actor] = 1;
        banks.change_cash(world, institution.bank, institution.agent, amount);
        donated += amount;
    };
    for (Row actor : members) {
        if (!corporate[actor] || retained[actor] <= 0) continue;
        double amount = std::min(retained[actor] * (emergency ? institution.corporate_emergency : institution.corporate_normal), world.actors.cash[actor]);
        if (amount > 0) { transfer(actor, amount); retained[actor] -= amount; }
    }
    for (Row actor : members) {
        if (!eligible[actor]) continue;
        wealth.value(world, banks, actor);
        ranked.push_back(actor);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [&](Row a, Row b) { return wealth.cached[a] > wealth.cached[b]; });
    size_t count = std::min(ranked.size(), std::max<size_t>(1, ranked.size() * institution.fraction));
    for (size_t i = 0; i < count; ++i) {
        Row actor = ranked[i];
        double value = wealth.cached[actor];
        if (value <= institution.threshold) continue;
        double deposit = banks.deposit_balance(institution.bank, world.actors.objects[actor]);
        double amount = std::min((value - institution.threshold) * (emergency ? institution.wealthy_emergency : institution.wealthy_normal), world.actors.cash[actor] + deposit);
        double withdrawal = std::min({amount, std::max(0.0, amount - world.actors.cash[actor]), deposit});
        if (withdrawal > 0)
            banks.withdraw(world, institution.bank, world.actors.objects[actor], withdrawal,
                           {world.actors.regions[actor], turn, "charity_donation"});
        transfer(actor, amount);
    }
    institution.collected += donated;
    double cash = banks.liquid_cash(world, institution.bank, institution.agent);
    if (cash > 0)
        banks.deposit(world, institution.bank, institution.agent, cash,
                      {institution.regions.front(), turn, "charity_donation_reserve"});
}
void Charity::save(World& world) const {
    for (const auto& institution : institutions) {
        if (institution.object == missing) continue;
        world.dictionary_put(world.field(institution.object, "log"), "donations_collected", world.source.add_number(institution.collected));
        Row hungry = world.source.add_number(0); world.source.set_integer(hungry, institution.hungry);
        world.set_attribute(institution.object, "_hungry_count", hungry);
    }
    for (Row actor = 0; actor < retained.size(); ++actor) if (corporate[actor])
        world.set_attribute(world.actors.objects[actor], "retained_earnings", world.source.add_number(retained[actor]));
}
}
