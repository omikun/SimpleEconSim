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
uint32_t good_index(World& world, std::string_view name) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row good = world.source.child(goods, i);
        if (world.source.string(world.source.field(good, "name")) == name)
            return world.source.integer(world.source.field(good, "value"));
    }
    return UINT32_MAX;
}
void cleanup_dead_employment(World& world, Row actor) {
    Row object = world.actors.objects[actor];
    Row employer = world.attribute(object, "employer");
    if (employer == missing || world.source.is_null(employer)) return;
    employer = world.resolve(employer);
    Row employees = world.attribute(employer, "employees");
    if (employees != missing && !world.source.is_null(employees)) {
        Row items = world.source.field(world.resolve(employees), "items");
        std::vector<Row> retained;
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row employee = world.source.child(items, i);
            if (world.resolve(employee) != object) retained.push_back(employee);
        }
        world.source.replace_children(items, retained);
    }
    world.set_attribute(object, "employer", world.source.add_null());
}
double settle_estate(World& world, BankSettlement& banks, InstitutionFood& institutions,
                     Row region, Row actor_row, uint64_t turn) {
    auto& source = world.source;
    Row deceased = world.actors.objects[actor_row];
    const Row bank = world.regions.banks[region];
    struct Heir { Row actor; Row person; };
    std::vector<Heir> heirs;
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
        bool indexed = false;
        for (Row row = 0; row < world.actors.objects.size(); ++row)
            if (world.actors.objects[row] == person) {
                if (world.actors.alive[row]) heirs.push_back({row, person});
                indexed = true;
                break;
            }
        // Births append to the graph during this turn, while the hot actor
        // columns are rebuilt at the next phase boundary. They remain valid
        // estate heirs even though they have no indexed actor row yet.
        if (!indexed) {
            Row alive = world.field(person, "alive");
            if (alive != missing && world.source.nodes[alive].tag == 't')
                heirs.push_back({missing, person});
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
            const auto& heir = heirs[i];
            double amount = share + (i == 0 ? remainder : 0);
            if (heir.actor != missing) {
                world.actors.cash[heir.actor] += amount;
                world.actors.cash_floating[heir.actor] = true;
            } else {
                world.set_attribute(heir.person, "cash",
                    source.add_number(number(world, heir.person, "cash") + amount));
            }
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
        Row charity = world.field(institution, "charity");
        Row gov_agent = missing;
        if (!source.is_null(government))
            gov_agent = world.resolve(world.field(world.resolve(government), "agent"));
        Row gov_inventory = missing;
        if (gov_agent != missing) for (Row row = 0; row < world.actors.objects.size(); ++row)
            if (world.actors.objects[row] == gov_agent) {
                gov_inventory = world.actors.inventory_offsets[row];
                break;
            }
        const auto food = good_index(world, "food");
        for (uint32_t good = 0; good < end - begin; ++good) {
            double amount = world.actors.inventory[begin + good];
            if (amount > 0 && good == food && !source.is_null(charity))
                institutions.receive_charity_food(world, region, amount);
            else if (amount > 0 && gov_inventory != missing)
                world.actors.inventory[gov_inventory + good] += amount;
            world.actors.inventory[begin + good] = 0;
        }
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
            std::vector<Heir> recipients;
            for (const auto& heir : heirs) {
                Row output = world.field(heir.person, "output");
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
            if (recipients.empty()) {
                recipients = heirs;
            }
            const double share = std::floor(amount / recipients.size());
            const double remainder = amount - share * recipients.size();
            for (size_t i = 0; i < recipients.size(); ++i) {
                const auto& heir = recipients[i];
                double amount = share + (i == 0 ? remainder : 0);
                if (heir.actor != missing) {
                    const uint32_t cell = world.actors.inventory_offsets[heir.actor] + good;
                    world.actors.inventory[cell] += amount;
                } else {
                    // A newborn can inherit before it is added to actor columns.
                    Row inventory = world.field(heir.person, "inventory");
                    Row items = world.source.field(world.resolve(inventory), "items");
                    std::vector<Row> values;
                    for (uint32_t j = 0; j < world.source.nodes[items].count; ++j)
                        values.push_back(world.source.child(items, j));
                    values[good] = source.add_number(source.numeric(values[good]) + amount);
                    source.replace_children(items, values);
                }
            }
        }
        world.actors.inventory[begin + good] = 0;
    }
    return 0;
}
}

Mortality::Mortality(World& state, RandomCache& random_cache, Nutrition& nutrition_state,
                     BankSettlement& settlement, Wealth& values, InstitutionFood& institution_food)
    : world(state), random(random_cache), nutrition(nutrition_state), banks(settlement), wealth(values),
      institutions(institution_food) {}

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
    cleanup_dead_employment(world, actor_row);
    double receipt = settle_estate(world, banks, institutions, region, actor_row, turn);
    if (government_inheritance) *government_inheritance = receipt;
    return true;
}
}
