#include "disease_progression.hpp"
#include <algorithm>
#include <cmath>
#include <string_view>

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
}

void DiseaseProgression::step_region(World& world, Random& random, Row region, uint64_t) const {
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
    world.set_attribute(tile, "active_pestilence_count", world.source.add_integer(int64_t(pestilence_cases)));
}
}
