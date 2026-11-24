#include "mortality.hpp"
#include "trade_routes.hpp"
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
bool last_of_profession(World& world, Row region, Row actor_row, std::string_view output) {
    if (world.flag(world.actors.objects[actor_row], "is_trader")
            || output == "gov") return false;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row row = world.regions.actor_roster[position];
        if (row == actor_row || !world.actors.alive[row]) continue;
        Row person = world.actors.objects[row];
        if (world.flag(person, "is_trader")) continue;
        if (world.actor_output_name(row) == output) return false;
    }
    return true;
}
uint32_t good_index(World& world, std::string_view name) {
    Row good = world.commodity_id(name);
    return good == missing ? UINT32_MAX : uint32_t(good);
}
void cleanup_dead_employment(World& world, Row actor) {
    Row object = world.actors.objects[actor];
    const Row employer_slot = world.employer_slot(object);
    if (employer_slot == missing) return;
    world.set_attribute(object, "employer", world.source.add_null());
}
void escheat_parked_goods(World& world, InstitutionFood& institutions, Row actor_row) {
    const Row actor = world.actors.objects[actor_row];
    const Row food = world.commodity_id("food");
    const Row wood = world.commodity_id("wood");
    const Row furniture = world.commodity_id("furniture");
    const auto parked = world.actors.parked_cargo[actor_row];
    for (const auto& cargo : parked) {
        if (cargo.region >= world.regions.objects.size()) continue;
        const Row tile = world.regions.objects[cargo.region];
        const Row institutions_object = world.field(tile, "_institutions");
        const Row government = institutions_object == missing || world.source.is_null(institutions_object)
            ? missing : world.field(institutions_object, "gov");
        Row government_agent = missing;
        Row government_row = missing;
        if (government != missing && !world.source.is_null(government)) {
            const Row agent_ref = world.field(world.resolve(government), "agent");
            if (agent_ref != missing && !world.source.is_null(agent_ref)) {
                government_agent = world.resolve(agent_ref);
                government_row = world.actor_row(government_agent);
            }
        }
        for (uint32_t good = 0; good < cargo.goods.size(); ++good) {
            const double amount = cargo.goods[good];
            if (amount <= 0 || government_row == missing) continue;
            if (good == food) {
                institutions.receive_government_food(world, cargo.region, amount);
            } else if (good == wood || good == furniture) {
                const uint32_t begin = world.actors.inventory_offsets[government_row];
                const uint32_t end = world.actors.inventory_offsets[government_row + 1];
                if (good < end - begin) {
                    const double updated = world.actors.inventory[begin + good] + amount;
                    world.actors.inventory[begin + good] = updated;
                    world.set_actor_inventory_graph_number(government_row, good, updated);
                }
            }
        }
    }
    world.clear_parked_inventory(actor);
    world.set_attribute(actor, "parked_foreign", world.new_dictionary());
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
        Row row = world.actor_row(person);
        bool indexed = row != missing;
        if (indexed && world.actors.alive[row]) heirs.push_back({row, person});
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

    const Row company_row = world.actors.company_owner_slots[actor_row];
    if (company_row != missing && company_row < world.actors.objects.size()) {
        Row company = world.actors.objects[company_row];
        Row successor = missing;
        double greatest_cash = -std::numeric_limits<double>::infinity();
        for (const auto& heir : heirs) {
            const double cash = heir.actor == missing ? number(world, heir.person, "cash")
                                                        : world.actors.cash[heir.actor];
            if (successor == missing || cash > greatest_cash) {
                successor = heir.person;
                greatest_cash = cash;
            }
        }
        if (successor == missing && world.actors.alive[company_row]
                && world.has_actor_role(company_row, CorporationRole)) {
            double earliest_hire = std::numeric_limits<double>::infinity();
            for (Row employee = 0; employee < world.actors.objects.size(); ++employee) {
                if (!world.actors.alive[employee] || world.employer_slot(world.actors.objects[employee]) != company_row)
                    continue;
                const double hired_at = number(world, world.actors.objects[employee], "hired_at", earliest_hire);
                if (successor == missing || hired_at < earliest_hire) {
                    successor = world.actors.objects[employee];
                    earliest_hire = hired_at;
                }
            }
        }
        world.set_attribute(deceased, "company_owned", source.add_null());
        world.actors.company_owned[actor_row] = 0;
        world.actors.company_owner_slots[actor_row] = missing;
        world.actors.actor_state_dirty[actor_row] = 1;
        if (successor != missing) {
            Row successor_row = world.actor_row(successor);
            world.set_attribute(company, "owner", world.reference(successor));
            world.set_attribute(successor, "company_owned", world.reference(company));
            if (successor_row != missing) {
                world.actors.company_owned[successor_row] = 1;
                world.actors.company_owner_slots[successor_row] = company_row;
                world.actors.actor_state_dirty[successor_row] = 1;
            }
        } else if (world.actors.alive[company_row]
                && world.has_actor_role(company_row, CorporationRole)) {
            const Row employee_begin = world.actors.employee_offsets[company_row];
            const Row employee_end = world.actors.employee_offsets[company_row + 1];
            for (Row i = employee_begin; i < employee_end; ++i) {
                Row employee = world.actors.employee_rows[i];
                world.set_attribute(world.actors.objects[employee], "employer", source.add_null());
                world.actors.employers[employee] = missing;
            }
            world.actors.employee_index_dirty = true;
            world.set_attribute(company, "owner", source.add_null());
            world.set_attribute(company, "is_corporation", source.add_boolean(false));
            world.actors.role_flags[company_row] &= ~uint8_t(CorporationRole);
            world.actors.actor_state_dirty[company_row] = 1;
        }
    }

    if (bank == missing) {
        world.set_attribute(deceased, "is_homesteader", source.add_boolean(false));
        Row estates = world.attribute(world.regions.objects[region], "unclaimed_estates");
        if (estates == missing || source.is_null(estates)) {
            estates = world.new_list({});
            world.set_attribute(world.regions.objects[region], "unclaimed_estates", estates);
        }
        Row items = source.field(world.resolve(estates), "items");
        source.append_child(items, world.reference(deceased));
        return 0;
    }

    escheat_parked_goods(world, institutions, actor_row);

    std::vector<Row> living_heirs;
    living_heirs.reserve(heirs.size());
    for (const auto& heir : heirs) living_heirs.push_back(world.reference(heir.person));
    banks.settle_estate_debt(world, world.regions.banks[region], deceased,
                             living_heirs, region, turn);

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
                world.change_actor_cash(heir.actor, amount);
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
        world.set_actor_cash(actor_row, 0);
        const uint32_t begin = world.actors.inventory_offsets[actor_row];
        const uint32_t end = world.actors.inventory_offsets[actor_row + 1];
        Row charity = world.field(institution, "charity");
        Row gov_agent = missing;
        if (!source.is_null(government))
            gov_agent = world.resolve(world.field(world.resolve(government), "agent"));
        Row gov_inventory = missing;
        Row gov_row = gov_agent == missing ? missing : world.actor_row(gov_agent);
        if (gov_row != missing) gov_inventory = world.actors.inventory_offsets[gov_row];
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
    world.set_actor_cash(actor_row, 0);

    const uint32_t begin = world.actors.inventory_offsets[actor_row];
    const uint32_t end = world.actors.inventory_offsets[actor_row + 1];
    for (uint32_t good = 0; good < end - begin; ++good) {
        double amount = world.actors.inventory[begin + good];
        if (amount <= 0) continue;
        if (!heirs.empty()) {
            std::vector<Heir> recipients;
            for (const auto& heir : heirs) {
                if (world.actor_output_for_object(heir.person) == good) recipients.push_back(heir);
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
                        double* government_inheritance, TradeRoutes* trade_routes) {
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
    bool disease_attributed = false;

    if (!starved) {
        static constexpr double age_risk[] = {.0002, .0003, .0007, .0013, .0025,
                                               .006, .013, .027, .06, .13};
        const double age = std::max(0.0, double(turn) - world.actors.birth_round[actor_row]);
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
        const double attrition = std::max(0.0, world.actors.health_attrition[actor_row]);
        if (attrition > 0) probability *= 1.0 + std::min(3.0, attrition * 1.5);
        const double probability_without_disease = probability;
        bool disease_adjusted = false;
        if (world.disease_enabled) {
            Row diseases = world.attribute(object, "diseases");
            if (diseases != missing && !world.source.is_null(diseases)) {
                Row items = world.source.field(world.resolve(diseases), "items");
                bool pestilence = false;
                for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                    Row disease = world.source.child(items, i);
                    if (world.source.string(disease) == "pestilence") pestilence = true;
                }
                if (pestilence) {
                    probability = std::max(probability, std::min(.65, .35 *
                        (1.0 + .35 * world.actors.hungry_steps[actor_row])));
                    disease_adjusted = probability > probability_without_disease;
                } else {
                    probability *= 1.0 + std::min(4.0, .45 * world.source.nodes[items].count);
                    disease_adjusted = probability > probability_without_disease;
                }
            }
        }

        if (last_of_profession(world, region, actor_row,
                               world.actor_output_name(actor_row))) return false;
        const double death_draw = random.uniform();
        died = death_draw <= probability;
        disease_attributed = died && disease_adjusted && death_draw > probability_without_disease;
    }

    if (!died) return false;
    world.actors.alive[actor_row] = false;
    world.set_attribute(object, "alive", world.source.add_boolean(false));
    const std::string_view cause = starved ? "starvation"
        : disease_attributed ? "disease" : "age_or_health";
    world.set_attribute(object, "death_cause", world.source.add_text(cause));
    world.set_attribute(object, "death_recorded_turn", world.source.add_integer(int64_t(turn)));
    Row region_object = world.regions.objects[region];
    Row region_name = world.attribute(region_object, "name");
    if (region_name != missing && !world.source.is_null(region_name))
        world.set_attribute(object, "death_region", world.source.add_text(world.source.string(region_name)));
    Row cause_counts = world.attribute(region_object, "deaths_by_cause_this_turn");
    if (cause_counts == missing || world.source.is_null(cause_counts)) {
        cause_counts = world.new_dictionary();
        world.set_attribute(region_object, "deaths_by_cause_this_turn", cause_counts);
    }
    Row previous_count = world.dictionary_find(cause_counts, cause);
    const int64_t count = previous_count == missing ? 1 : world.source.integer(previous_count) + 1;
    world.dictionary_put(cause_counts, cause, world.source.add_integer(count));
    world.actor_roster_dirty = true;
    if (starved) {
        world.set_attribute(object, "died_of_starvation", world.source.add_boolean(true));
        if (died_of_starvation) *died_of_starvation = true;
    }
    cleanup_dead_employment(world, actor_row);
    if (trade_routes) trade_routes->reclaim_actor_cargo(object);
    double receipt = settle_estate(world, banks, institutions, region, actor_row, turn);
    if (government_inheritance) *government_inheritance = receipt;
    return true;
}
}
