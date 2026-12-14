#include "corporate_production.hpp"
#include "corporate_governance.hpp"
#include "production_helpers.hpp"
#include <algorithm>
#include <cmath>

namespace coc {
namespace {
double scalar(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
bool truthy(World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return false;
    const auto tag = world.source.nodes[value].tag;
    if (tag == 't') return true;
    if (tag == 'f') return false;
    if (tag == 'i' || tag == 'd') return world.source.numeric(value) != 0;
    return false;
}
double shift_multiplier(double hours) {
    if (hours <= 0) return 0;
    return hours >= 8 ? std::min(1.5, 1 + .5 * (hours - 8) / 8)
                      : std::max(.25, hours / 8);
}
double effort(World& world, Row worker, Row firm, uint64_t firm_id, double main_work) {
    const Row firm_row = world.actor_row(firm);
    const double firm_hours = firm_row == missing ? 8 : world.actor_shift_hours(firm_row);
    Row contract = world.attribute(worker, "labor_agreement");
    double hours = firm_hours, pace = 1;
    if (contract != missing && !world.source.is_null(contract)) {
        contract = world.resolve(contract);
        const double employer_id = scalar(world, contract, "firm_id", -1);
        const Row active = world.attribute(contract, "active");
        if (employer_id == double(firm_id) && truthy(world, active)) {
            hours = scalar(world, contract, "hours", firm_hours);
            pace = scalar(world, contract, "pace", 1);
        }
    }
    hours = std::clamp(hours, 0.0, 16.0);
    pace = std::clamp(pace, .25, 2.0);
    const Row worker_row = world.actor_row(worker);
    if (worker_row == missing) throw std::runtime_error("Corporate worker outside actor index");
    const double stored_fatigue = world.actors.work_fatigue[worker_row];
    const double fatigue = std::clamp(stored_fatigue, 0.0, 4.0);
    const double pace_factor = std::min(1.25, pace) + std::max(0.0, pace - 1.25) * .15;
    const double result = shift_multiplier(hours) * pace_factor * std::max(.4, 1 - fatigue * .20)
                        * std::max(0.0, main_work);
    const double next_fatigue = std::max(0.0, stored_fatigue + std::max(0.0, hours - 8) * .025
                                        + std::max(0.0, pace - 1) * .20 - .05);
    world.set_attribute(worker, "work_fatigue", world.source.add_number(next_fatigue));
    world.set_attribute(worker, "workplace_accident",
                        world.source.add_boolean(hours >= 14 || pace >= 1.75));
    return result;
}
}

void produce_corporation_actor(World& world, RandomCache& random, const WorkAllocation& work,
                               CoreHistories& histories, Row region, Row firm_row,
                               const std::vector<uint32_t>& producer_count,
                               uint64_t turn, RecordWriter& evidence) {
    using namespace production_detail;
    const Row firm = world.actors.objects[firm_row];
    if (!world.actors.alive[firm_row] || !world.flag(firm, "is_corporation")
            || world.flag(firm, "business_closed") || world.flag(firm, "is_government")
            || world.flag(firm, "is_trader") || world.flag(firm, "military_unit_id")
            || world.flag(firm, "_on_strike")) return;
    const auto output = world.actor_output_name(firm_row);
    if (output.empty() || output == "food" || output == "gov" || output == "none") return;
    const Row recipe = recipe_for(world, region, output);
    if (recipe == missing || recipe_flag(world, recipe, "import_only")) return;
    const uint32_t good = enum_id(world, output);
    if (good == missing) return;
    const double base = recipe_number(world, recipe, "production");
    const double max_inventory = recipe_number(world, recipe, "maxinv");
    const double input_count = recipe_number(world, recipe, "numInput");
    if (base <= 0 || max_inventory <= 0) return;

    std::vector<Row> employees;
    uint32_t all_employees = 0;
    const size_t employee_count = world.employee_count(firm_row);
    for (size_t i = 0; i < employee_count; ++i) {
        const Row worker = world.employee_at(firm_row, i);
        if (world.actors.regions[worker] != region || world.actors.employers[worker] != firm_row) continue;
        ++all_employees;
        if (world.actors.alive[worker] && !world.actor_work_withheld(worker)) employees.push_back(worker);
    }
        const double capacity = max_inventory * (1 + all_employees);
        const uint32_t begin = world.actors.inventory_offsets[firm_row];
        const uint32_t end = world.actors.inventory_offsets[firm_row + 1];
        if (good >= end - begin || world.actors.inventory[begin + good] / capacity >= 1) return;
        // Vertically integrated firms run their internal upstream divisions first
        // (e.g. iron_ore -> iron inside a tools corp), consuming real worker slots.
        const size_t vertical_slots = corporate_governance::produce_vertical_inputs(
            world, histories, region, firm_row, employees.size(), turn, evidence);
        const size_t downstream_workers = (vertical_slots < employees.size())
            ? (employees.size() - vertical_slots) : 0;
        if (downstream_workers == 0) return;

        const Row input = world.dictionary_find(recipe, "input");
        const uint32_t input_good = input == missing || world.source.is_null(input)
            ? missing : enum_id(world, enum_name(world, input));
        if (input_count > 0 && (input_good == missing || input_good >= end - begin
                || world.actors.inventory[begin + input_good] < input_count)) return;
        const uint32_t active_slots = input_count > 0
            ? std::min<uint32_t>(downstream_workers, uint32_t(world.actors.inventory[begin + input_good] / input_count))
            : uint32_t(downstream_workers);
        if (!active_slots) return;

        const uint32_t worker_count = uint32_t(employees.size());
        const double coefficient = worker_count < 4 ? .15 : worker_count < 8 ? .20
                                 : worker_count < 12 ? .25 : .30;
        const double synergy = 1 + coefficient * worker_count;
        double effort_total = 0;
        for (Row worker : employees)
            effort_total += effort(world, world.actors.objects[worker], firm,
                                   world.actors.ids[firm_row], work.main_hours(worker));
        const double shift = employees.empty() ? 0 : effort_total / employees.size();
        double per_slot = base * synergy * terrain_factor(world, region, output) * shift;
        const double machinery = scalar(world, firm, "machinery_level", 1);
        const double broken = scalar(world, firm, "broken_machinery");
        const double working_machinery = std::max(0.0, machinery - broken);
        if (working_machinery < 1) per_slot *= .5;
        else if (working_machinery > 1) per_slot *= 1 + .45 * std::min(3.5, working_machinery - 1);

        // Corporate output discipline (MR = MC): dominant firms (>=25% local sector share)
        // throttle utilization when local demand/supply < 1.0 to hold supply slightly below
        // demand (~1.08) and protect margins instead of dumping into a glut.
        double throttle_mult = 1.0;
        {
            double sector_workers = double(worker_count);
            if (good < producer_count.size()) sector_workers = std::max(sector_workers, double(producer_count[good]) + double(worker_count));
            const double market_share = sector_workers > 0.0 ? double(worker_count) / sector_workers : 0.0;
            if (market_share >= 0.25) {
                Row dr_log = world.attribute(world.regions.objects[region], "demand_ratio_log");
                if (dr_log != missing && !world.source.is_null(dr_log)) {
                    Row items = world.source.field(world.resolve(dr_log), "items");
                    for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                        Row pair = world.source.child(items, k);
                        if (enum_name(world, world.source.child(pair, 0)) != output) continue;
                        Row series = world.resolve(world.source.child(pair, 1));
                        Row vals = world.source.nodes[series].tag == 'l' ? series : world.source.field(series, "items");
                        if (world.source.nodes[vals].count > 0) {
                            const double last_ds = world.source.numeric(world.source.child(vals, world.source.nodes[vals].count - 1));
                            if (last_ds > 0.0 && last_ds < 1.0)
                                throttle_mult = std::clamp(last_ds / 1.08, 0.25, 1.0);
                        }
                        break;
                    }
                }
            }
        }
        per_slot *= throttle_mult;
        world.set_attribute(firm, "output_throttle_ratio", world.source.add_number(throttle_mult));

        const double inventory = world.actors.inventory[begin + good];
        double chance = 1 / (1 + std::max(0.0, world.actors.hungry_steps[firm_row]) * .2);
        if (output == "wood" && good < producer_count.size() && producer_count[good] > 0)
            chance *= std::min(1.0, recipe_number(world, recipe, "maxtotalprod")
                    / producer_count[good] / base);
        chance *= std::max(0.0, 1 - inventory / capacity);
        uint32_t successful_slots = 0;
        std::vector<double> draws;
        draws.reserve(active_slots);
        for (uint32_t slot = 0; slot < active_slots; ++slot) {
            const double draw = random.uniform();
            draws.push_back(draw);
            if (draw < chance) ++successful_slots;
        }
        if (!successful_slots) return;
        double steam_bonus = 1.0;
        {
            const uint32_t coal_good = enum_id(world, "coal");
            if (coal_good != missing && coal_good < end - begin && world.actors.inventory[begin + coal_good] >= 1.0) {
                Row ul = world.attribute(world.regions.objects[region], "unlocked_techs");
                bool has_steam = false, has_dynamo = false, has_coking = false, has_bessemer = false, has_kilns = false;
                if (ul != missing && !world.source.is_null(ul)) {
                    Row uobj = world.resolve(ul);
                    Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
                    for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                        Row r = world.resolve(world.source.child(uitems, k));
                        if (world.source.nodes[r].tag != 's') continue;
                        auto ts = world.source.string(r);
                        if (ts == "steam_engines") has_steam = true;
                        else if (ts == "dynamo_electrification") has_dynamo = true;
                        else if (ts == "coal_coking") has_coking = true;
                        else if (ts == "bessemer_steel") has_bessemer = true;
                        else if (ts == "continuous_ceramic_kilns") has_kilns = true;
                    }
                }
                const double coal_burn = std::min(world.actors.inventory[begin + coal_good],
                                                  std::max(1.0, std::ceil(0.25 * double(successful_slots))));
                if ((output == "iron" || output == "tools") && (has_bessemer || has_coking)) {
                    world.actors.inventory[begin + coal_good] -= coal_burn;
                    steam_bonus = (has_bessemer && working_machinery > 1.01) ? 1.65 : 1.40;
                } else if (output == "porcelain" && has_kilns) {
                    world.actors.inventory[begin + coal_good] -= coal_burn;
                    steam_bonus = 1.40;
                } else if ((output == "iron_ore" || output == "coal") && (has_steam || has_dynamo)) {
                    world.actors.inventory[begin + coal_good] -= coal_burn;
                    steam_bonus = has_dynamo ? 1.40 : 1.25;
                } else if (output != "coal" && (has_dynamo || has_steam)) {
                    world.actors.inventory[begin + coal_good] -= coal_burn;
                    steam_bonus = has_dynamo ? 1.45 : 1.25;
                }
            }
        }
        double blast_bonus = 1.0;
        if (output == "iron_ore" || output == "coal") {
            const uint32_t nit_good = enum_id(world, "nitrates");
            if (nit_good != missing && nit_good < end - begin && world.actors.inventory[begin + nit_good] >= 1.0) {
                Row ul = world.attribute(world.regions.objects[region], "unlocked_techs");
                if (ul != missing && !world.source.is_null(ul)) {
                    Row uobj = world.resolve(ul);
                    Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
                    for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                        Row r = world.resolve(world.source.child(uitems, k));
                        if (world.source.nodes[r].tag == 's' && world.source.string(r) == "gunpowder_blasting") {
                            const double nit_burn = std::min(world.actors.inventory[begin + nit_good],
                                                             std::max(1.0, std::ceil(0.25 * double(successful_slots))));
                            world.actors.inventory[begin + nit_good] -= nit_burn;
                            blast_bonus = 1.40;
                            break;
                        }
                    }
                }
            }
        }
        const double inputs_used = input_count * successful_slots;
        double units = static_cast<int64_t>(successful_slots * per_slot * steam_bonus * blast_bonus);
        if (output == "prepared_food" && input_count > 0) units = std::min(units, inputs_used);
        if (units <= 0) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\"corporation_production_zero\",\"actor_id\":"
                     << world.actors.ids[firm_row] << ",\"successful_slots\":" << successful_slots
                     << ",\"production_per_slot\":" << per_slot
                     << ",\"inputs_not_consumed\":" << inputs_used << "}\n";
            return;
        }
        if (input_count > 0) world.actors.inventory[begin + input_good] -= inputs_used;
        world.actors.inventory[begin + good] += units;
        histories.set_production(region, good, units);
        const double output_price = recipe_number(world, recipe, "price", 1);
        const Row input_recipe = input_count > 0
            ? recipe_for(world, region, enum_name(world, input)) : missing;
        const double input_price = input_recipe == missing ? 0
            : recipe_number(world, input_recipe, "price", 1);
        const double wage = world.actor_wage(firm_row, 1);
        const double wages_paid = all_employees * wage;
        const double safety_cost = scalar(world, firm, "safety_investment") * all_employees;
        const double surplus = std::max(0.0, units * output_price - inputs_used * input_price
                                        - wages_paid - safety_cost);
        const double exploitation = wages_paid > 0 ? surplus / wages_paid : 0;
        world.set_attribute(firm, "surplus_value_extracted", world.source.add_number(surplus));
        world.set_attribute(firm, "rate_of_exploitation", world.source.add_number(exploitation));
        histories.add_firm_surplus(region, surplus, wages_paid);
        evidence << "{\"turn\":" << turn << ",\"kind\":\"corporation_production\",\"actor_id\":"
                 << world.actors.ids[firm_row] << ",\"good\":\"" << output << "\",\"units\":" << units
                 << ",\"working_employees\":" << worker_count << ",\"active_slots\":" << active_slots
                 << ",\"successful_slots\":" << successful_slots << ",\"probability\":" << chance
                 << ",\"surplus_value\":" << surplus << ",\"draws\":[";
        for (size_t i = 0; i < draws.size(); ++i) {
            if (i) evidence << ',';
            evidence << draws[i];
        }
        evidence << "]}\n";
}
}
