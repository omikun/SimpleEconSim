#include "mortality.hpp"
#include <algorithm>
#include <cmath>
#include <deque>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
std::string_view good_name(World& world, Row value) {
    value = world.resolve(value);
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}
bool last_of_profession(World& world, Row region, Row actor_row, std::string_view output) {
    if (world.flag(world.actors.objects[actor_row], "is_trader")
            || output == "gov") return false;
    for (Row row = world.regions.actor_offsets[region]; row < world.regions.actor_offsets[region + 1]; ++row) {
        if (row == actor_row || !world.actors.alive[row]) continue;
        Row person = world.actors.objects[row];
        if (world.flag(person, "is_trader")) continue;
        if (good_name(world, world.field(person, "output")) == output) return false;
    }
    return true;
}
double settle_estate(World& world, BankSettlement& banks, Row region, Row actor_row, uint64_t turn) {
    auto& source = world.source;
    Row deceased = world.actors.objects[actor_row];
    const Row bank = world.regions.banks[region];
    std::vector<Row> heirs;
    std::deque<Row> pending;
    Row descendants = world.attribute(deceased, "descendants");
    auto append_descendants = [&](Row person) {
        Row list = world.attribute(person, "descendants");
        if (list == missing || source.is_null(list)) return;
        Row items = source.field(world.resolve(list), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            pending.push_back(source.child(items, i));
    };
    if (descendants != missing && !source.is_null(descendants)) {
        Row items = source.field(world.resolve(descendants), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            pending.push_back(source.child(items, i));
    }
    std::vector<uint64_t> seen;
    while (!pending.empty()) {
        Row reference = pending.front(); pending.pop_front();
        Row person = world.resolve(reference);
        Row id_cell = world.field(person, "id");
        uint64_t id = source.integer(id_cell);
        if (std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
        seen.push_back(id);
        for (Row row = 0; row < world.actors.objects.size(); ++row)
            if (world.actors.objects[row] == person && world.actors.alive[row]) {
                heirs.push_back(row);
                break;
            }
        append_descendants(person);
    }

    double estate_cash = std::max(0.0, world.actors.cash[actor_row]);
    const double deposit = banks.deposit_balance(bank, deceased);
    if (deposit > 0) estate_cash += banks.withdraw(world, bank, deceased, deposit,
        {region, turn, "estate_deposit_distribution"});
    if (!heirs.empty()) {
        const double share = std::floor(estate_cash / heirs.size());
        const double remainder = estate_cash - share * heirs.size();
        for (size_t i = 0; i < heirs.size(); ++i) {
            Row heir = heirs[i];
            world.actors.cash[heir] += share + (i == 0 ? remainder : 0);
            world.actors.cash_floating[heir] = true;
        }
    } else {
        Row institution = world.field(world.regions.objects[region], "_institutions");
        Row government = world.field(institution, "gov");
        double government_receipt = 0;
        if (!source.is_null(government)) {
            Row gov_agent = world.resolve(world.field(world.resolve(government), "agent"));
            double probate = 0;
            Row rate = world.attribute(world.resolve(government), "probate_fee_rate");
            if (rate != missing && !source.is_null(rate)) probate = source.numeric(rate);
            government_receipt = estate_cash * std::clamp(probate, 0.0, 1.0);
            banks.change_cash(world, bank, gov_agent, government_receipt);
            Row charity = world.field(institution, "charity");
            if (source.is_null(charity)) {
                double remainder = estate_cash * (1 - std::clamp(probate, 0.0, 1.0));
                banks.change_cash(world, bank, gov_agent, remainder);
                government_receipt += remainder;
            }
            else banks.change_cash(world, bank, world.resolve(world.field(world.resolve(charity), "agent")),
                                   estate_cash * (1 - std::clamp(probate, 0.0, 1.0)));
        }
        world.actors.cash[actor_row] = 0;
        world.actors.cash_floating[actor_row] = true;
        const uint32_t begin = world.actors.inventory_offsets[actor_row];
        const uint32_t end = world.actors.inventory_offsets[actor_row + 1];
        if (!source.is_null(government)) {
            Row institution = world.field(world.regions.objects[region], "_institutions");
            Row gov = world.resolve(world.field(world.resolve(world.field(institution, "gov")), "agent"));
            for (Row row = 0; row < world.actors.objects.size(); ++row) if (world.actors.objects[row] == gov) {
                const uint32_t gov_begin = world.actors.inventory_offsets[row];
                for (uint32_t good = 0; good < end - begin; ++good)
                    world.actors.inventory[gov_begin + good] += world.actors.inventory[begin + good];
                break;
            }
        }
        for (uint32_t good = 0; good < end - begin; ++good) world.actors.inventory[begin + good] = 0;
        return government_receipt;
    }
    world.actors.cash[actor_row] = 0;
    world.actors.cash_floating[actor_row] = true;

    const uint32_t begin = world.actors.inventory_offsets[actor_row];
    const uint32_t end = world.actors.inventory_offsets[actor_row + 1];
    for (uint32_t good = 0; good < end - begin; ++good) {
        double amount = world.actors.inventory[begin + good];
        if (amount <= 0) continue;
        if (!heirs.empty()) {
            std::vector<Row> recipients;
            for (Row heir : heirs) {
                Row output = world.field(world.actors.objects[heir], "output");
                Row schema = source.field(source.root, "goods");
                for (uint32_t j = 0; j < source.nodes[schema].count; ++j) {
                    Row entry = source.child(schema, j);
                    if (source.string(source.field(entry, "name")) == good_name(world, output)
                            && source.integer(source.field(entry, "value")) == good) {
                        recipients.push_back(heir);
                        break;
                    }
                }
            }
            if (recipients.empty()) recipients = heirs;
            const double share = std::floor(amount / recipients.size());
            const double remainder = amount - share * recipients.size();
            for (size_t i = 0; i < recipients.size(); ++i) {
                Row heir = recipients[i];
                const uint32_t cell = world.actors.inventory_offsets[heir] + good;
                world.actors.inventory[cell] += share + (i == 0 ? remainder : 0);
            }
        }
        world.actors.inventory[begin + good] = 0;
    }
    return 0;
}
}

Mortality::Mortality(World& state, RandomCache& random_cache, Nutrition& nutrition_state,
                     BankSettlement& settlement, Wealth& values)
    : world(state), random(random_cache), nutrition(nutrition_state), banks(settlement), wealth(values) {}

bool Mortality::attempt(Row region, Row actor_row, uint64_t turn,
                        double cost_of_living, size_t current_population,
                        double carrying_capacity, bool* died_of_starvation,
                        double* government_inheritance) {
    if (died_of_starvation) *died_of_starvation = false;
    if (government_inheritance) *government_inheritance = 0;
    if (!world.actors.alive[actor_row]) return false;
    Row object = world.actors.objects[actor_row];
    world.set_attribute(object, "died_of_starvation", world.source.add_boolean(false));

    const double deficit = std::max(0.0, nutrition.deficit(actor_row));
    const double baseline = std::max(1.0, nutrition.baseline_need(actor_row));
    const double reserve = std::max(0.0, nutrition.reserve(actor_row));
    const double hazard = std::min(.8, (1.0 - std::exp(-.7 * deficit / baseline))
                                           * std::exp(-reserve / 5000.0));
    const double starvation_draw = hazard > 0 ? random.uniform() : 1.0;
    const bool starved = hazard > 0 && starvation_draw < hazard;
    bool died = starved;

    if (!starved) {
        static constexpr double age_risk[] = {.0002, .0003, .0007, .0013, .0025,
                                               .006, .013, .027, .06, .13};
        const double age = std::max(0.0, double(turn) - number(world, object, "birth_round"));
        const size_t band = std::min<size_t>(size_t(age / 15.0), std::size(age_risk) - 1);
        double probability = age_risk[band];
        Row institution = world.field(world.regions.objects[region], "_institutions");
        Row government = world.field(institution, "gov");
        if (!world.source.is_null(government))
            probability *= std::max(0.0, number(world, world.resolve(government), "mortality_multiplier", 1.0));

        const double wealth_value = wealth.value(world, banks, actor_row);
        if (age < 105 && probability > 0 && wealth_value > cost_of_living) {
            const double age_weight = std::max(0.0, 1.0 - std::pow(age / 105.0, 6.0));
            double wealth_factor = std::clamp(std::pow(cost_of_living / std::max(.01, wealth_value), 2.0), .01, 1.0);
            Row parent_wealth = world.attribute(object, "_birth_parent_wealth");
            const double protection_until = number(world, object, "_birth_protection_until");
            if (parent_wealth != missing && !world.source.is_null(parent_wealth)
                    && double(turn) < protection_until) {
                const double inherited_factor = std::clamp(
                    std::pow(cost_of_living / std::max(.01, world.source.numeric(parent_wealth)), 2.0), .01, 1.0);
                const double fade = std::clamp((protection_until - double(turn)) / 25.0, 0.0, 1.0);
                wealth_factor = wealth_factor * (1.0 - fade) + inherited_factor * fade;
            }
            probability *= 1.0 - (1.0 - wealth_factor) * age_weight;
        }
        const double threshold = carrying_capacity * .85;
        if (current_population > threshold) {
            const double overage = current_population - threshold;
            probability *= 1.0 + (overage / (carrying_capacity * .15)) * 4.0;
        }
        const double attrition = std::max(0.0, number(world, object, "health_attrition"));
        if (attrition > 0) probability *= 1.0 + std::min(3.0, attrition * 1.5);

        Row output = world.field(object, "output");
        if (last_of_profession(world, region, actor_row, good_name(world, output))) return false;
        died = random.uniform() <= probability;
    }

    if (!died) return false;
    world.actors.alive[actor_row] = false;
    world.actor_table_dirty = true;
    world.set_attribute(object, "alive", world.source.add_boolean(false));
    if (starved) {
        world.set_attribute(object, "died_of_starvation", world.source.add_boolean(true));
        if (died_of_starvation) *died_of_starvation = true;
    }
    double receipt = settle_estate(world, banks, region, actor_row, turn);
    if (government_inheritance) *government_inheritance = receipt;
    return true;
}
}
