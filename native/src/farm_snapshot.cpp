#include "farm_opening.hpp"

namespace coc {
namespace {
Row integer(World& world, int64_t value) {
    Row cell = world.source.add_number(0);
    world.source.set_integer(cell, value);
    return cell;
}
Row empty(World& world) { Row row = world.source.nodes.size(); world.source.nodes.push_back({}); return row; }
void num(World& world, Row dict, std::string_view key, double value) {
    world.dictionary_put(dict, key, world.source.add_number(value));
}
void boolean(World& world, Row dict, std::string_view key, bool value) {
    Row row = world.source.nodes.size(); world.source.nodes.push_back({value ? 't' : 'f', 0, 0, 0});
    world.dictionary_put(dict, key, row);
}
}
void FarmOpening::save(World& world) {
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        if (saved[region]) continue;
        if (world.regions.food_economy_v2[region]) {
            saved[region] = true;
            continue;
        }
        Row book = world.new_dictionary();
        Row reservations = world.new_dictionary();
        for (const auto& farm : farms) {
            if (farm.region != region) continue;
            std::string id = "farm:" + farm.plot + ":" + std::to_string(world.actors.ids[farm.actor]);
            Row values = world.new_dictionary();
            world.dictionary_put(values, "id", world.source.add_text(id));
            world.dictionary_put(values, "plot_id", world.source.add_text(farm.plot));
            world.dictionary_put(values, "operator_id", integer(world, world.actors.ids[farm.actor]));
            num(world, values, "area", farm.area);
            world.dictionary_put(values, "food_milli", integer(world, farm.grain));
            world.dictionary_put(values, "crop", empty(world));
            world.dictionary_put(values, "created_turn", integer(world, opening_turn));
            num(world, values, "loss_remainder", 0);
            num(world, values, "storage_capacity", farm.storage);
            world.dictionary_put(values, "work_history", world.new_dictionary());
            num(world, values, "harvest_total", 0);
            world.dictionary_put(values, "employer_id", empty(world));
            world.dictionary_put(book, id, values);
            Row seed = world.new_dictionary();
            world.dictionary_put(seed, "seed", integer(world, farm.seed));
            world.dictionary_put(reservations, id + ":food", seed);
        }
        Row object = world.regions.objects[region];
        world.set_attribute(object, "farms", book);
        world.set_region_food_economy_version(region, true);
        Row accounts = world.attribute(object, "food_accounts");
        if (accounts == missing) {
            accounts = world.new_dictionary();
            world.set_attribute(object, "food_accounts", accounts);
            world.dictionary_put(accounts, "version", integer(world, 2));
            world.dictionary_put(accounts, "events", world.new_list({}));
            world.dictionary_put(accounts, "sequence", integer(world, 0));
        }
        world.dictionary_put(accounts, "reservations", reservations);
        const auto& endowment = endowments[region];
        Row initialization = world.new_dictionary();
        world.dictionary_put(initialization, "mode", world.source.add_text(
            world.regions.food_opening_balanced[region] ? "balanced" : "authored"));
        world.dictionary_put(initialization, "turn", integer(world, opening_turn));
        auto phase = (opening_turn + world.regions.seasonal_phase_offset[region]) % 10;
        world.dictionary_put(initialization, "phase", integer(world, phase));
        num(world, initialization, "prior_private_stock", endowment.before);
        num(world, initialization, "synthetic_prior_harvest", endowment.harvest);
        num(world, initialization, "declared_pantry_carryover", endowment.pantry);
        num(world, initialization, "seed_reserved", endowment.seed);
        num(world, initialization, "area", endowment.area);
        Row assumptions = world.attribute(object, "food_migration_assumptions");
        world.dictionary_put(initialization, "migration_assumptions", assumptions == missing ? empty(world) : assumptions);
        Row feasibility = world.new_dictionary();
        num(world, feasibility, "basic_cycle_requirement", endowment.ordinary * 10);
        num(world, feasibility, "land_yield_ceiling_before_work_and_shocks", endowment.cycle);
        num(world, feasibility, "private_bridge_food", endowment.private_bridge);
        auto until = phase == 6 ? 1 : ((6 + 10 - phase) % 10 == 0 ? 10 : (6 + 10 - phase) % 10);
        num(world, feasibility, "bridge_requirement_before_first_harvest", endowment.ordinary * until);
        boolean(world, feasibility, "private_bridge_sufficient", endowment.private_bridge >= endowment.ordinary * until);
        boolean(world, feasibility, "land_ceiling_sufficient", endowment.cycle >= endowment.ordinary * 10);
        boolean(world, feasibility, "balanced_mode_requires_postharvest_phase",
                !world.regions.food_opening_balanced[region] || phase == 7 || phase == 8 || phase == 9);
        world.dictionary_put(initialization, "feasibility", feasibility);
        world.set_attribute(object, "food_initialization", initialization);
        saved[region] = true;
    }
}
}
