#include "disease_progression.hpp"
#include "core_histories.hpp"
#include "funds.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view key, double fallback = 0) {
    Row value = world.attribute(object, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
bool has_disease(World& world, Row items, std::string_view name) {
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
        if (world.source.string(world.source.child(items, i)) == name) return true;
    return false;
}
bool has_building(World& world, Row region, std::string_view wanted) {
    Row buildings = world.attribute(region, "buildings");
    if (buildings == missing || world.source.is_null(buildings)) return false;
    Row items = world.source.field(world.resolve(buildings), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row building = world.resolve(world.source.child(items, i));
        Row name = world.attribute(building, "name");
        if (name != missing && world.source.string(name) == wanted) return true;
    }
    return false;
}
bool has_clinic(World& world, Row region) {
    Row buildings = world.attribute(region, "buildings");
    if (buildings == missing || world.source.is_null(buildings)) return false;
    Row items = world.source.field(world.resolve(buildings), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row building = world.resolve(world.source.child(items, i));
        Row type = world.attribute(building, "type");
        if (type == missing) continue;
        const auto name = world.source.string(type);
        if (name == "municipal_clinic" || name == "sanatorium") return true;
    }
    return false;
}
bool has_technology(World& world, Row region, std::string_view wanted) {
    Row nation = world.attribute(region, "owner_nation");
    if (nation == missing || world.source.is_null(nation)) return false;
    Row technologies = world.attribute(world.resolve(nation), "unlocked_techs");
    if (technologies == missing || world.source.is_null(technologies)) return false;
    Row items = world.source.field(world.resolve(technologies), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
        if (world.source.string(world.source.child(items, i)) == wanted) return true;
    return false;
}
bool test_risk(Random& random, double risk, double cap) {
    return random.uniform() < std::min(cap, risk);
}
void assess_pollution_health(World& world, Row region, uint64_t turn) {
    const Row tile = world.regions.objects[region];
    const double petition = number(world, tile, "pollution_petition_rate", .05);
    const double revolt = number(world, tile, "pollution_revolt_rate", .20);
    if (!(0 < petition && petition < revolt && revolt <= 1))
        throw std::runtime_error("Invalid pollution health thresholds");
    uint64_t residents = 0, affected = 0;
    std::array<uint64_t, 3> disease_counts{};
    std::vector<uint64_t> participant_ids;
    std::unordered_set<uint64_t> blocked;
    constexpr std::array<std::string_view, 3> pollution_diseases = {
        "respiratory", "waterborne", "chemical"};
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
                || world.has_actor_role(actor, GovernmentRole) || world.actors.military[actor]) continue;
        ++residents;
        Row person = world.actors.objects[actor];
        Row disease_cell = world.field(person, "diseases");
        if (disease_cell == missing || world.source.is_null(disease_cell)) continue;
        Row items = world.source.field(world.resolve(disease_cell), "items");
        bool person_affected = false;
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            const auto name = world.source.string(world.source.child(items, i));
            auto found = std::find(pollution_diseases.begin(), pollution_diseases.end(), name);
            if (found == pollution_diseases.end()) continue;
            person_affected = true;
            ++disease_counts[size_t(found - pollution_diseases.begin())];
        }
        affected += person_affected;
        if (person_affected) blocked.insert(world.actors.ids[actor]);
    }
    const double rate = double(affected) / std::max<uint64_t>(1, residents);
    const std::string_view stage = rate >= revolt ? "revolt" : rate >= petition ? "petition" : "quiet";
    Row old_state = world.attribute(tile, "pollution_health_state");
    Row old_stage = old_state == missing || world.source.is_null(old_state)
        ? missing : world.dictionary(old_state, "stage");
    const std::string_view previous = old_stage == missing ? std::string_view("quiet")
        : world.source.string(old_stage);
    if (stage == "revolt") {
        for (Row position = world.regions.actor_offsets[region];
             position < world.regions.actor_offsets[region + 1]; ++position) {
            Row actor = world.regions.actor_roster[position];
            if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
                    || world.has_actor_role(actor, GovernmentRole) || world.actors.military[actor]
                    || world.has_actor_role(actor, TraderRole) || !blocked.count(world.actors.ids[actor])) continue;
            const double born = world.actors.birth_round[actor];
            const double age = born < 0 ? double(turn) - born
                : (world.actors.founding_age_offset[actor] > 0
                    ? world.actors.founding_age_offset[actor] : 22) + std::max(0.0, double(turn) - born);
            if (age >= 14) participant_ids.push_back(world.actors.ids[actor]);
        }
    }
    blocked.clear();
    for (uint64_t id : participant_ids) blocked.insert(id);
    world.regions.pollution_revolt_ids[region] = blocked;
    std::vector<Row> id_values;
    id_values.reserve(participant_ids.size());
    for (uint64_t id : participant_ids)
        id_values.push_back(world.source.add_integer(int64_t(id)));
    Row ids = world.new_set(id_values);
    Row disease_summary = world.new_dictionary();
    for (size_t i = 0; i < pollution_diseases.size(); ++i) if (disease_counts[i])
        world.dictionary_put(disease_summary, pollution_diseases[i],
                             world.source.add_integer(int64_t(disease_counts[i])));
    Row state = world.new_dictionary();
    world.dictionary_put(state, "turn", world.source.add_integer(int64_t(turn)));
    world.dictionary_put(state, "stage", world.source.add_text(stage));
    world.dictionary_put(state, "rate", world.source.add_number(rate));
    world.dictionary_put(state, "resident_count", world.source.add_integer(int64_t(residents)));
    world.dictionary_put(state, "affected_count", world.source.add_integer(int64_t(affected)));
    world.dictionary_put(state, "disease_counts", disease_summary);
    world.dictionary_put(state, "petition_threshold", world.source.add_number(petition));
    world.dictionary_put(state, "revolt_threshold", world.source.add_number(revolt));
    world.dictionary_put(state, "revolt_participant_ids", ids);
    world.set_attribute(tile, "pollution_health_state", state);
    world.set_attribute(tile, "pollution_revolt_ids", ids);
    const double last_petition = number(world, tile, "pollution_petition_turn", -5);
    if (stage != previous || (stage != "quiet" && double(turn) - last_petition >= 5))
        world.set_attribute(tile, "pollution_petition_turn", world.source.add_integer(int64_t(turn)));
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        world.actors.work_withheld[actor] = world.flag(world.actors.objects[actor], "is_striking")
            || world.flag(world.actors.objects[actor], "in_revolt")
            || blocked.count(world.actors.ids[actor]);
    }
}
}

void DiseaseProgression::step_region(World& world, Random& random, Funds& funds,
                                     CoreHistories& histories, Row region, uint64_t turn) const {
    if (!world.disease_enabled) return;
    const Row tile = world.regions.objects[region];
    const bool sewer = has_building(world, tile, "trunk_sewer");
    const bool germ_theory = has_technology(world, tile, "germ_theory_antisepsis");
    const bool pharmaceuticals = has_technology(world, tile, "pharmaceutical_chemistry");
    const bool biological_pest_control = has_technology(world, tile, "biological_pest_control");
    const double nutrition_density = number(world, tile, "nutrition_density", 1.0);
    const double air_pollution = number(world, tile, "pollution_air");
    const double pesticide_residue = number(world, tile, "pesticide_residue");
    const bool uses_pesticides = world.flag(tile, "use_pesticides") || world.flag(tile, "mandate_pesticides");
    uint64_t population = 0, pestilence_cases = 0;
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
        ++population;
        Row person = world.actors.objects[actor];
        Row disease_cell = world.field(person, "diseases");
        if (world.source.is_null(disease_cell)) {
            disease_cell = world.new_list({});
            world.set_attribute(person, "diseases", disease_cell);
        }
        Row disease_items = world.source.field(world.resolve(disease_cell), "items");
        if (has_disease(world, disease_items, "pestilence")) ++pestilence_cases;
    }
    const double carrying_capacity = std::max(1.0, number(world, tile, "carrying_capacity",
        number(world, tile, "max_agents", 100.0)));
    if (pestilence_cases == 0) {
        uint64_t chronically_hungry = 0;
        std::vector<Row> candidates, fallback_candidates;
        for (Row position = world.regions.actor_offsets[region];
             position < world.regions.actor_offsets[region + 1]; ++position) {
            Row actor = world.regions.actor_roster[position];
            if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
            Row person = world.actors.objects[actor];
            const bool hungry = world.actors.hungry_steps[actor] >= 2;
            chronically_hungry += hungry;
            Row cell = world.field(person, "diseases");
            Row items = cell == missing || world.source.is_null(cell)
                ? missing : world.source.field(world.resolve(cell), "items");
            fallback_candidates.push_back(actor);
            if (hungry && (items == missing || !has_disease(world, items, "pestilence")))
                candidates.push_back(actor);
        }
        const double granary = number(world, tile, "granary_stock", 10.0);
        const double capacity = number(world, tile, "carrying_capacity",
            number(world, tile, "capacity", 100.0));
        const bool famine = population >= 10 && granary <= 1.0
            && chronically_hungry >= population * .15 && nutrition_density < .75
            && double(population) / std::max(1.0, capacity) >= .70;
        const uint64_t outbreak_turns = famine
            ? uint64_t(std::max(0.0, number(world, tile, "famine_outbreak_turns")) + 1)
            : uint64_t(std::max(0.0, number(world, tile, "famine_outbreak_turns") - 1));
        world.set_attribute(tile, "famine_outbreak_turns", world.source.add_integer(int64_t(outbreak_turns)));
        if (famine && outbreak_turns >= 2) {
            double probability = std::min(.90, .40 * (outbreak_turns - 1));
            if (sewer) probability *= .40;
            if (germ_theory) probability *= .20;
            if (random.uniform() < probability) {
                if (candidates.empty()) candidates = std::move(fallback_candidates);
                if (!candidates.empty()) {
                    Row patient = candidates[random.below(candidates.size())];
                    Row person = world.actors.objects[patient];
                    Row cell = world.field(person, "diseases");
                    if (cell == missing || world.source.is_null(cell)) {
                        cell = world.new_list({});
                        world.set_attribute(person, "diseases", cell);
                    }
                    Row items = world.source.field(world.resolve(cell), "items");
                    world.source.append_child(items, world.source.add_text("pestilence"));
                    pestilence_cases = 1;
                    world.set_attribute(tile, "pestilence_origin_turn",
                                        world.source.add_integer(int64_t(turn)));
                }
            }
        }
    }
    const uint64_t starting_pestilence_cases = pestilence_cases;
    world.set_attribute(tile, "active_pestilence_count", world.source.add_integer(int64_t(pestilence_cases)));

    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
        Row person = world.actors.objects[actor];
        Row disease_cell = world.field(person, "diseases");
        Row disease_items = world.source.field(world.resolve(disease_cell), "items");
        double hunger = world.actors.hungry_steps[actor];
        const double attrition_before = world.actors.health_attrition[actor];
        if (!has_disease(world, disease_items, "malnutrition")
                && (nutrition_density < .85 || hunger > 0)) {
            const double risk = .05 * std::max(0.0, 1.0 - nutrition_density) + .08 * hunger;
            if (test_risk(random, risk, .60))
                world.source.append_child(disease_items, world.source.add_text("malnutrition"));
        }
        const double water = world.regions.pollution_water[region];
        if (!has_disease(world, disease_items, "waterborne") && !sewer && water > 20) {
            double risk = (water - 20) * .004;
            if (germ_theory) risk *= .35;
            if (test_risk(random, risk, .50))
                world.source.append_child(disease_items, world.source.add_text("waterborne"));
        }
        if (!has_disease(world, disease_items, "respiratory") && air_pollution > 15) {
            const double risk = (air_pollution - 15) * .0035;
            if (test_risk(random, risk, .50))
                world.source.append_child(disease_items, world.source.add_text("respiratory"));
        }
        const bool food_worker = world.actor_output_name(actor) == "food";
        if (!has_disease(world, disease_items, "chemical")
                && (uses_pesticides || pesticide_residue > 15) && !biological_pest_control) {
            double risk = .02 + (food_worker ? .05 : 0);
            if (pesticide_residue > 25) risk += (pesticide_residue - 25) * .002;
            if (pharmaceuticals) risk *= .50;
            if (test_risk(random, risk, .60))
                world.source.append_child(disease_items, world.source.add_text("chemical"));
        }
        if (!has_disease(world, disease_items, "pestilence") && starting_pestilence_cases > 0) {
            const double crowding = std::clamp(double(population) / carrying_capacity, .5, 2.5);
            const double susceptibility = 1.0 + .40 * hunger + .80 * std::max(0.0, .85 - nutrition_density);
            double risk = .10 * (starting_pestilence_cases / std::max(1.0, population * .20))
                * crowding * susceptibility;
            if (sewer) risk *= .45;
            if (germ_theory) risk *= .25;
            if (test_risk(random, risk, .70))
                world.source.append_child(disease_items, world.source.add_text("pestilence"));
        }
        uint32_t count = world.source.nodes[disease_items].count;
        if (!count) continue;
        bool pestilence = has_disease(world, disease_items, "pestilence");
        const double attrition = std::min(2.5, attrition_before + .025 * count + (pestilence ? .08 : 0));
        world.actors.health_attrition[actor] = attrition;
        world.set_attribute(person, "health_attrition", world.source.add_number(attrition));
        world.set_attribute(person, "despair", world.source.add_number(std::min(1.0,
            number(world, person, "despair") + .03 * count + (pestilence ? .10 : 0))));
        if (pestilence) ++pestilence_cases;
    }
    constexpr std::array<std::string_view, 5> disease_names = {
        "malnutrition", "waterborne", "respiratory", "chemical", "pestilence"};
    std::array<uint64_t, 5> cases{};
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
        Row person = world.actors.objects[actor];
        Row disease_cell = world.field(person, "diseases");
        if (disease_cell == missing || world.source.is_null(disease_cell)) continue;
        Row items = world.source.field(world.resolve(disease_cell), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            const auto name = world.source.string(world.source.child(items, i));
            auto found = std::find(disease_names.begin(), disease_names.end(), name);
            if (found != disease_names.end()) ++cases[size_t(found - disease_names.begin())];
        }
    }

    const bool universal = has_technology(world, tile, "universal_healthcare_system");
    const bool clinic = has_clinic(world, tile);
    const double treatment_cost = 20.0 * (germ_theory ? .80 : 1.0) * (universal ? .70 : 1.0);
    bool public_healthcare = world.flag(tile, "public_healthcare_decree") || universal;
    Row province_ref = world.attribute(tile, "province");
    if (!public_healthcare && province_ref != missing && !world.source.is_null(province_ref))
        public_healthcare = world.flag(world.resolve(province_ref), "public_healthcare_decree");
    Row government = world.field(world.field(tile, "_institutions"), "gov");
    Row government_agent = missing;
    if (government != missing && !world.source.is_null(government)) {
        Row agent = world.field(world.resolve(government), "agent");
        if (agent != missing && !world.source.is_null(agent)) government_agent = world.resolve(agent);
    }
    const bool can_public = public_healthcare && government_agent != missing;
    uint64_t untreated = 0;
    double private_spending = 0, public_spending = 0;
    pestilence_cases = 0;
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
        Row person = world.actors.objects[actor];
        Row disease_cell = world.field(person, "diseases");
        if (disease_cell == missing || world.source.is_null(disease_cell)) continue;
        Row items = world.source.field(world.resolve(disease_cell), "items");
        std::vector<Row> active;
        active.reserve(world.source.nodes[items].count);
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
            active.push_back(world.source.child(items, i));
        std::vector<Row> remaining;
        remaining.reserve(active.size());
        for (Row disease_value : active) {
            const auto name = world.source.string(disease_value);
            Row provider = missing;
            auto is_provider = [&](Row candidate) {
                return candidate != actor && world.actors.alive[candidate]
                    && !world.has_actor_role(candidate, CorporationRole);
            };
            if (public_healthcare) {
                for (Row search = world.regions.actor_offsets[region];
                     search < world.regions.actor_offsets[region + 1]; ++search) {
                    Row candidate = world.regions.actor_roster[search];
                    const auto output = world.actor_output_name(candidate);
                    if (is_provider(candidate) && (output == "furniture" || output == "wood")
                            && world.actors.objects[candidate] != government_agent) {
                        provider = candidate;
                        break;
                    }
                }
                if (provider == missing && government_agent != missing)
                    provider = world.actor_row(government_agent);
            } else {
                for (std::string_view output_wanted : {"furniture", "wood"}) {
                    for (Row search = world.regions.actor_offsets[region];
                         search < world.regions.actor_offsets[region + 1]; ++search) {
                        Row candidate = world.regions.actor_roster[search];
                        if (is_provider(candidate) && world.actor_output_name(candidate) == output_wanted) {
                            provider = candidate;
                            break;
                        }
                    }
                    if (provider != missing) break;
                }
                if (provider == missing && government_agent != missing
                        && world.actors.objects[actor] != government_agent)
                    provider = world.actor_row(government_agent);
                if (provider == missing) for (Row search = world.regions.actor_offsets[region];
                    search < world.regions.actor_offsets[region + 1]; ++search) {
                    Row candidate = world.regions.actor_roster[search];
                    if (is_provider(candidate)) { provider = candidate; break; }
                }
            }
            const bool public_payment = can_public && funds.cash(funds.bind(government_agent)) >= treatment_cost;
            const bool private_payment = !public_payment && world.actors.cash[actor] >= treatment_cost;
            if (!public_payment && !private_payment) {
                ++untreated;
                const double attrition = std::min(2.5, world.actors.health_attrition[actor] + .04);
                world.actors.health_attrition[actor] = attrition;
                world.set_attribute(person, "health_attrition", world.source.add_number(attrition));
                world.set_attribute(person, "despair", world.source.add_number(std::min(1.0,
                    number(world, person, "despair") + .05)));
                remaining.push_back(disease_value);
                continue;
            }

            Row payer = public_payment ? government_agent : person;
            Row payee = provider == missing ? missing : world.actors.objects[provider];
            if (payee != missing && payee != payer) {
                funds.change(funds.bind(payer), -treatment_cost);
                funds.change(funds.bind(payee), treatment_cost);
            }
            if (public_payment) public_spending += treatment_cost;
            else {
                private_spending += treatment_cost;
                world.set_attribute(person, "medical_expenses_paid", world.source.add_number(
                    number(world, person, "medical_expenses_paid") + treatment_cost));
            }
            world.set_attribute(person, "medical_treatments_count", world.source.add_integer(
                int64_t(number(world, person, "medical_treatments_count") + 1)));
            double cure_chance = (pharmaceuticals || clinic) ? .95 : .80;
            double recovery = public_payment ? .15 : .10;
            if (name == "pestilence")
                cure_chance = (pharmaceuticals || clinic) ? .65 : germ_theory ? .40 : .15;
            const bool cured = random.uniform() < cure_chance;
            if (cured) {
                const double attrition = std::max(0.0, world.actors.health_attrition[actor] - recovery);
                world.actors.health_attrition[actor] = attrition;
                world.set_attribute(person, "health_attrition", world.source.add_number(attrition));
            } else remaining.push_back(disease_value);
        }
        world.source.replace_children(items, remaining);
        if (has_disease(world, items, "pestilence")) ++pestilence_cases;
    }
    world.set_attribute(tile, "active_pestilence_count", world.source.add_integer(int64_t(pestilence_cases)));
    assess_pollution_health(world, region, turn);
    histories.set_disease_summary(world, region, cases, private_spending, public_spending, untreated);
}
}
