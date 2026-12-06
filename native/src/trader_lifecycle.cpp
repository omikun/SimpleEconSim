#include "trader_lifecycle.hpp"
#include "graph_helpers.hpp"
#include <algorithm>
#include <string_view>
#include <stdexcept>

namespace coc {
namespace {
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    return graph_region_or_attr_number(world, object, name, fallback);
}

void write_number(World& world, Row object, std::string_view name, double value) {
    Row cell = world.attribute(object, name);
    if (cell == missing) world.set_attribute(object, name, world.source.add_number(value));
    else world.source.set_number(cell, value);
}

double committed_goods(const World& world, Row actor) {
    Row actor_row = world.actor_row(actor);
    if (actor_row == missing) return 0;
    Row begin = world.actors.inventory_offsets[actor_row];
    Row size = world.actors.inventory_offsets[actor_row + 1] - begin;
    double committed = 0;
    Row goods = world.source.field(world.source.root, "goods");
    const uint32_t good_count = std::min(size, world.source.nodes[goods].count);
    for (uint32_t good = 0; good < good_count; ++good) {
        Row object = world.source.child(goods, good);
        const std::string_view name = world.source.string(world.source.field(object, "name"));
        if (name == "none" || name == "transport") continue;
        const Row cell = begin + good;
        const double quantity = world.actors.inventory_export[cell] + world.actors.inventory_foreign[cell];
        committed += quantity * world.actors.cost_basis[cell];
    }
    for (const auto& parked : world.actors.parked_cargo[actor_row])
        for (uint32_t good = 0; good < good_count && good < parked.goods.size(); ++good) {
            Row object = world.source.child(goods, good);
            const std::string_view name = world.source.string(world.source.field(object, "name"));
            if (name != "none" && name != "transport")
                committed += parked.goods[good] * world.actors.cost_basis[begin + good];
        }
    return committed;
}

std::string_view enum_name(const World& world, Row value) {
    return graph_enum_name(world, value);
}

double recipe_price(const World& world, Row region, std::string_view good) {
    Row row = world.region_row(region), recipe = world.region_recipe(row, world.commodity_id(good));
    Row price = recipe == missing ? missing : world.dictionary(recipe, "price");
    return price == missing || world.source.is_null(price) ? 0 : world.source.numeric(price);
}

bool has_arbitrage_neighbor(const World& world, Row region) {
    std::vector<Row> destinations;
    Row neighbors = world.attribute(region, "neighbors");
    if (neighbors != missing && !world.source.is_null(neighbors)) {
        Row values = world.source.field(world.resolve(neighbors), "items");
        for (uint32_t i = 0; i < world.source.nodes[values].count; ++i)
            destinations.push_back(world.resolve(world.source.child(world.source.child(values, i), 1)));
    }
    if (destinations.empty()) {
        Row destination = world.attribute(region, "destination_region");
        if (destination != missing && !world.source.is_null(destination))
            destinations.push_back(world.resolve(destination));
    }
    for (Row other : destinations) {
        for (auto good : {"food", "wood", "furniture"}) {
            if (recipe_price(world, region, good) < recipe_price(world, other, good) * .95)
                return true;
        }
    }
    return false;
}

void remove_from_employer(World& world, Row worker) {
    const Row worker_slot = world.actor_row(worker);
    const Row employer_slot = worker_slot == missing ? missing : world.actors.employers[worker_slot];
    if (employer_slot == missing) return;
    Row employer_obj = world.actors.objects[employer_slot];
    Row employees_field = world.attribute(employer_obj, "employees");
    if (employees_field != missing && !world.source.is_null(employees_field)) {
        Row employees = world.source.field(world.resolve(employees_field), "items");
        if (employees != missing) {
            std::vector<Row> retained;
            for (uint32_t i = 0; i < world.source.nodes[employees].count; ++i) {
                Row item = world.source.child(employees, i);
                if (world.resolve(item) != worker) retained.push_back(item);
            }
            world.source.replace_children(employees, retained);
        }
    }
    Row agreement = world.attribute(worker, "labor_agreement");
    if (agreement != missing && !world.source.is_null(agreement))
        world.set_attribute(world.resolve(agreement), "active", world.source.add_boolean(false));
    world.set_attribute(worker, "employer", world.source.add_null());
    world.actors.employers[worker_slot] = missing;
    world.actors.employee_index_dirty = true;
}

std::string_view actor_profession(const World& world, Row actor) {
    const Row employer = world.actors.employers[actor];
    if (employer == missing && world.flag(world.actors.objects[actor], "is_native_child")
            && !world.actors.has_primary_livelihood[actor])
        return {};
    std::string_view profession = employer == missing
        ? world.actor_output_name(actor) : world.actor_output_name(employer);
    if ((profession.empty() || profession == "none") && employer == missing
            && world.actors.outputs[actor] == missing && world.actors.has_primary_livelihood[actor]) {
        Row livelihood = world.attribute(world.actors.objects[actor], "primary_livelihood");
        if (livelihood != missing && !world.source.is_null(livelihood)) {
            livelihood = world.resolve(livelihood);
            Row name = world.source.nodes[livelihood].tag == 's'
                ? livelihood : world.source.field(livelihood, "name");
            if (name != missing && !world.source.is_null(name)) profession = world.source.string(name);
        }
    }
    return (profession.empty() || profession == "none" || profession == "gov") ? std::string_view{} : profession;
}

bool is_working_adult(const World& world, Row actor, uint64_t turn) {
    if (!world.actors.alive[actor]) return false;
    Row obj = world.actors.objects[actor];
    if (world.flag(obj, "is_corporation") || world.flag(obj, "is_government")
            || world.flag(obj, "is_trader") || world.flag(obj, "is_lord")
            || world.flag(obj, "in_workhouse"))
        return false;
    Row mil = world.attribute(obj, "military_unit_id");
    if (mil != missing && !world.source.is_null(mil)) return false;
    Row sc = world.attribute(obj, "social_class");
    if (sc != missing && !world.source.is_null(sc) && world.source.nodes[sc].tag == 's'
            && world.source.string(sc) == "constable")
        return false;
    if (world.flag(obj, "is_native_child") && double(turn) - world.actors.birth_round[actor] < 14)
        return false;
    return true;
}

bool permit_voluntary_departure(World& world, Row actor, Row region, uint64_t turn) {
    std::string_view profession = actor_profession(world, actor);
    if (profession.empty()) return true;

    Row region_object = world.regions.objects[region];
    Row state = world.attribute(region_object, "career_transition_state");
    const bool has_prepared_state = state != missing && !world.source.is_null(state)
        && world.flag(world.resolve(state), "prepared");
    if (!has_prepared_state) {
        const size_t floor = size_t(std::max(0.0, number(world, region_object, "career_minimum_workers", 4.0)));
        size_t count = 0;
        for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
            Row peer = world.regions.actor_roster[pos];
            if (is_working_adult(world, peer, turn) && actor_profession(world, peer) == profession)
                ++count;
        }
        return count > floor;
    }
    state = world.resolve(state);
    Row budgets = world.dictionary(state, "budgets");
    Row budget = budgets == missing ? missing : world.dictionary_find(budgets, profession);
    if (budget == missing || world.source.is_null(budget)) return false;
    const double used = number(world, budget, "used");
    const double quota = number(world, budget, "quota");
    if (used >= quota) return false;

    Row committed = world.dictionary(state, "committed");
    Row ids = committed == missing || world.source.is_null(committed)
        ? missing : world.source.field(world.resolve(committed), "items");
    const uint64_t actor_id = world.actors.ids[actor];
    if (ids != missing) for (uint32_t i = 0; i < world.source.nodes[ids].count; ++i)
        if (world.source.integer(world.source.child(ids, i)) == actor_id) return false;

    Row used_cell = world.dictionary_find(budget, "used");
    if (used_cell == missing) world.dictionary_put(budget, "used", world.source.add_number(used + 1));
    else world.source.set_number(used_cell, used + 1);
    std::vector<Row> rows;
    if (ids != missing) for (uint32_t i = 0; i < world.source.nodes[ids].count; ++i)
        rows.push_back(world.source.child(ids, i));
    rows.push_back(world.source.add_integer(int64_t(actor_id)));
    world.set_attribute(state, "committed", world.new_list(rows));
    return true;
}

bool region_has_good_inventory(const World& world, Row region, uint32_t good_id) {
    const Row reg = world.region_row(region);
    if (reg == missing) return true;
    for (Row pos = world.regions.actor_offsets[reg]; pos < world.regions.actor_offsets[reg + 1]; ++pos) {
        Row peer = world.regions.actor_roster[pos];
        if (!world.actors.alive[peer] || world.has_actor_role(peer, TraderRole)) continue;
        Row begin = world.actors.inventory_offsets[peer];
        Row size = world.actors.inventory_offsets[peer + 1] - begin;
        if (good_id < size && world.actors.inventory[begin + good_id] > 0.0) return true;
    }
    return false;
}

void make_trader(World& world, Row region, Row actor) {
    Row best_good = missing;
    double best_gap = -1;
    Row goods = world.attribute(region, "goods");
    Row destination = world.attribute(region, "destination_region");
    if (goods != missing && destination != missing && !world.source.is_null(destination)) {
        destination = world.resolve(destination);
        Row items = world.source.field(world.resolve(goods), "items");
        bool any_avail = false;
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row good = world.source.child(items, i);
            const auto name = enum_name(world, good);
            if (name == "none" || name == "gov" || name == "transport") continue;
            const uint32_t gid = world.commodity_id(name);
            if (gid != missing && region_has_good_inventory(world, region, gid)) { any_avail = true; break; }
        }
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row good = world.source.child(items, i);
            const auto name = enum_name(world, good);
            if (name == "none" || name == "gov" || name == "transport") continue;
            const uint32_t gid = world.commodity_id(name);
            if (any_avail && (gid == missing || !region_has_good_inventory(world, region, gid))) continue;
            const double lp = recipe_price(world, region, name);
            if (lp <= 0) continue;
            double gap = (recipe_price(world, destination, name) - lp) / lp;
            if (gap > best_gap) { best_gap = gap; best_good = good; }
        }
    }
    if (best_good == missing && goods != missing) {
        Row items = world.source.field(world.resolve(goods), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row good = world.source.child(items, i);
            if (enum_name(world, good) == "food") { best_good = good; break; }
        }
    }
    remove_from_employer(world, actor);
    world.set_attribute(actor, "is_trader", world.source.add_boolean(true));
    Row name = world.attribute(region, "name");
    world.set_attribute(actor, "home_region", name == missing || world.source.is_null(name)
        ? world.source.add_null() : world.source.add_text(world.source.string(name)));
    world.set_attribute(actor, "destination_region", destination == missing
        ? world.source.add_null() : world.attribute(region, "destination_region"));
    if (best_good != missing) world.set_attribute(actor, "trade_good", best_good);

    Row actor_slot = world.actor_row(actor);
    Row schema = world.source.field(world.source.root, "goods");
    for (auto wallet_name : {"inventory_export", "inventory_foreign"}) {
        for (uint32_t i = 0; i < world.source.nodes[schema].count; ++i) {
            Row entry = world.source.child(schema, i);
            if (world.source.string(world.source.field(entry, "name")) == "none") continue;
            uint32_t index = world.source.integer(world.source.field(entry, "value"));
            if (index >= world.actors.inventory_offsets[actor_slot + 1] - world.actors.inventory_offsets[actor_slot]) continue;
            if (wallet_name == std::string_view("inventory_export")) {
                world.actors.inventory_export[world.actors.inventory_offsets[actor_slot] + index] = 0;
                world.mark_actor_trade_inventory_dirty(actor_slot, index, true);
            } else {
                world.actors.inventory_foreign[world.actors.inventory_offsets[actor_slot] + index] = 0;
                world.mark_actor_trade_inventory_dirty(actor_slot, index, false);
            }
        }
    }
    world.set_attribute(actor, "trade_acquisition_lots", world.new_list({}));
    world.clear_parked_inventory(actor);
    world.set_attribute(actor, "parked_foreign", world.new_dictionary());
}
}

std::vector<Row> process_trader_exits(World& world, Row region, uint64_t turn) {
    std::vector<Row> exited;
    Row region_object = world.regions.objects[region];
    const bool tech_enabled = world.flag(region_object, "era1_2_tech_enabled");
    if (tech_enabled) {
        if (turn == 0 || turn % 10 != 0) return exited;
    } else {
        if (turn % 20 != 0) return exited;
    }
    const double cost_of_living = number(world, region_object, "cost_of_living", 11.25);
    double local_alt_wage = cost_of_living / 5.0;
    if (tech_enabled) {
        double wage_sum = 0.0;
        size_t wage_cnt = 0;
        for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
            Row a = world.regions.actor_roster[pos];
            if (!world.actors.alive[a] || !world.has_actor_role(a, CorporationRole)
                    || world.actors.business_closed[a]) continue;
            const double w = world.actor_wage(a, 0.0);
            if (w > 0.0) { wage_sum += w; ++wage_cnt; }
        }
        if (wage_cnt > 0) local_alt_wage = std::max(local_alt_wage, wage_sum / double(wage_cnt));
        const double fp = std::max(0.01, recipe_price(world, region_object, "food"));
        local_alt_wage = std::max(local_alt_wage, 0.5 * fp);
    }
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || !world.flag(object, "is_trader")) continue;
        std::string context = "read trader metrics";
        try {
        const double revenue = number(world, object, "_trader_revenue");
        const double previous = number(world, object, "_trader_revenue_check");
        write_number(world, object, "_trader_revenue_check", revenue);
        const double delta_rev = std::max(0.0, revenue - previous);
        if (tech_enabled) {
            write_number(world, object, "_trader_last_10t_rev", delta_rev);
            const double start_turn = number(world, object, "_trader_start_turn", 0.0);
            if (double(turn) - start_turn < 10.0) continue;
            context = "value committed inventory";
            if (committed_goods(world, object) > 0.5) continue;
            const double benchmark = 10.0 * 0.60 * local_alt_wage;
            if (delta_rev >= benchmark) continue;
        } else {
            context = "read trader age";
            const double age = double(turn) - world.actors.birth_round[actor];
            if (age < 40) continue;
            context = "value committed inventory";
            const double benchmark = cost_of_living + .02 * committed_goods(world, object);
            if (revenue - previous >= benchmark) continue;
        }
        context = "write exit state";
        world.set_attribute(object, "is_trader", world.source.add_boolean(false));
        world.set_attribute(object, "trade_good", world.source.add_null());
        world.set_attribute(object, "employer", world.source.add_null());
        exited.push_back(actor);
        } catch (const std::exception& error) {
            throw std::runtime_error("turn " + std::to_string(turn) + " actor "
                + std::to_string(world.actors.ids[actor]) + " " + context + ": " + error.what());
        }
    }
    return exited;
}

std::vector<Row> process_trader_conversions(World& world, const std::vector<Row>& actor_order,
                                            Row region, uint64_t turn, size_t living_count,
                                            RandomCache& random) {
    std::vector<Row> converted;
    if (turn == 0) return converted;
    Row region_object = world.regions.objects[region];
    Row neighbors = world.attribute(region_object, "neighbors");
    Row destination = world.attribute(region_object, "destination_region");
    if ((neighbors == missing || world.source.is_null(neighbors)
            || world.source.nodes[world.source.field(world.resolve(neighbors), "items")].count == 0)
            && (destination == missing || world.source.is_null(destination))) return converted;

    const bool tech_enabled = world.flag(region_object, "era1_2_tech_enabled");
    const size_t max_traders = size_t(double(living_count) * .2);
    size_t trader_count = 0;
    const auto begin = world.regions.actor_offsets[region];
    const auto end = world.regions.actor_offsets[region + 1];
    double trader_rev_sum = 0.0;
    size_t trader_rev_cnt = 0;
    double corp_wage_sum = 0.0;
    size_t corp_wage_cnt = 0;
    for (Row index = begin; index < end; ++index) {
        Row actor = actor_order[index];
        if (!world.actors.alive[actor]) continue;
        Row obj = world.actors.objects[actor];
        if (world.flag(obj, "is_trader")) {
            ++trader_count;
            if (tech_enabled) {
                const double r10 = number(world, obj, "_trader_last_10t_rev", -1.0);
                if (r10 >= 0.0) { trader_rev_sum += r10 / 10.0; ++trader_rev_cnt; }
            }
        } else if (tech_enabled && world.has_actor_role(actor, CorporationRole)
                && !world.actors.business_closed[actor]) {
            const double w = world.actor_wage(actor, 0.0);
            if (w > 0.0) { corp_wage_sum += w; ++corp_wage_cnt; }
        }
    }
    const bool arbitrage = has_arbitrage_neighbor(world, region_object);
    if (tech_enabled) {
        if (!arbitrage) return converted;
        const double fp = std::max(0.01, recipe_price(world, region_object, "food"));
        const double col = number(world, region_object, "cost_of_living", 11.25) / 5.0;
        const double w_local = std::max({0.5 * fp, col, corp_wage_cnt > 0 ? corp_wage_sum / double(corp_wage_cnt) : 0.0});
        // Expected per-turn trader earnings vs local alternative earnings
        const double avg_trader_rev = trader_rev_cnt > 0 ? (trader_rev_sum / double(trader_rev_cnt)) : (1.5 * w_local);
        const double premium = (avg_trader_rev - w_local) / std::max(0.1, w_local);
        if (premium <= 0.05) return converted;
        const double base_prob = std::clamp(0.002 + 0.015 * premium, 0.0, 0.025);
        const double min_capital = std::max(5.0, 20.0 * fp);
        for (Row index = begin; index < end; ++index) {
            Row actor = actor_order[index];
            Row object = world.actors.objects[actor];
            if (!world.actors.alive[actor] || world.flag(object, "is_corporation")
                    || world.flag(object, "is_trader")) continue;
            const bool child = world.flag(object, "is_native_child")
                && double(turn) - world.actors.birth_round[actor] < 14;
            if (child || world.actors.hungry_steps[actor] > 0 || world.actors.cash[actor] < min_capital) continue;
            Row parent = world.attribute(object, "parent");
            const bool parent_trader = parent != missing && !world.source.is_null(parent)
                && world.flag(world.resolve(parent), "is_trader");
            const double p_enter = std::min(0.04, parent_trader ? base_prob * 1.5 : base_prob);
            if (random.uniform() < p_enter && permit_voluntary_departure(world, actor, region, turn)) {
                make_trader(world, region_object, object);
                write_number(world, object, "_trader_start_turn", double(turn));
                converted.push_back(actor);
                ++trader_count;
            }
        }
        return converted;
    }
    for (Row index = begin; index < end; ++index) {
        Row actor = actor_order[index];
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "is_corporation")) continue;
        const bool is_trader = world.flag(object, "is_trader");
        Row parent = world.attribute(object, "parent");
        const bool parent_trader = parent != missing && !world.source.is_null(parent)
            && world.flag(world.resolve(parent), "is_trader");
        const bool child = world.flag(object, "is_native_child")
            && double(turn) - world.actors.birth_round[actor] < 14;
        if (parent_trader && !is_trader && !child && trader_count < max_traders
                && random.uniform() < .5) {
            if (permit_voluntary_departure(world, actor, region, turn)) {
                make_trader(world, region_object, object);
                converted.push_back(actor);
                ++trader_count;
            }
        } else if (!is_trader && !child && arbitrage
                && world.actors.cash[actor] >= 20 && world.actors.hungry_steps[actor] == 0
                && trader_count < max_traders && random.uniform() < .005) {
            if (permit_voluntary_departure(world, actor, region, turn)) {
                make_trader(world, region_object, object);
                converted.push_back(actor);
                ++trader_count;
            }
        }
    }
    return converted;
}
}
