#include "work_allocation.hpp"
#include "farm_rules.hpp"
#include "economic_ledger.hpp"
#include "production_helpers.hpp"
#include <algorithm>
#include <string_view>
#include <unordered_set>

namespace coc {
WorkAllocation::WorkAllocation(const World& world) {
    auto& source = world.source;
    rows.resize(world.regions.objects.size());
    prepared_turns.resize(world.regions.objects.size(), UINT64_MAX);
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) append_actor(world, actor);
    available.resize(human.size()); engineering.resize(human.size());
    main_work.resize(human.size()); used.resize(human.size()); commons_work.resize(human.size());
    assign_main.resize(human.size());
    farm_assignments.resize(human.size());
    saved_allocation_turns.resize(rows.size(), UINT64_MAX);
    saved_main_work.resize(human.size());
    for (Row region = 0; region < rows.size(); ++region) {
        Row allocation = world.attribute(world.regions.objects[region], "work_allocations");
        if (allocation == missing || source.is_null(allocation)) continue;
        Row clock = world.dictionary_find(allocation, "turn");
        if (clock == missing || source.numeric(clock) < 0) continue;
        saved_allocation_turns[region] = source.integer(clock);
        Row people = world.dictionary_find(allocation, "people");
        if (people == missing || source.is_null(people)) continue;
        Row entries = source.field(world.resolve(people), "items");
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row pair = source.child(entries, i);
            auto actor = actors_by_id.find(source.integer(source.child(pair, 0)));
            if (actor == actors_by_id.end() || world.actors.regions[actor->second] != region) continue;
            Row activities = world.dictionary_find(source.child(pair, 1), "activities");
            Row main = world.dictionary_find(activities, "main");
            saved_main_work[actor->second] = main == missing || source.is_null(main) ? 0 : source.numeric(main);
        }
    }
    for (Row region = 0; region < rows.size(); ++region)
        rows[region].reserve(world.regions.actor_offsets[region + 1] - world.regions.actor_offsets[region]);
}
bool WorkAllocation::withholds_work(const World& world, Row actor) const {
    return world.actor_work_withheld(actor);
}
void WorkAllocation::append_actor(const World& world, Row actor) {
    if (actor != human.size()) throw std::runtime_error("Work allocation actors must append in slot order");
    actors_by_id.emplace(world.actors.ids[actor], actor);
    actor_regions.push_back(world.actors.regions[actor]);
    Row object = world.actors.objects[actor];
    human.push_back(world.actors.alive[actor] && !world.flag(object, "is_corporation") && !world.flag(object, "is_government"));
    excluded.push_back(world.flag(object, "military_unit_id") || world.flag(object, "in_workhouse"));
    has_primary.push_back(world.actors.has_primary_livelihood[actor]);
    Row employer = world.actors.employers[actor];
    Row producer = employer == missing ? actor : employer;
    food_profession.push_back(world.actor_output(producer) == world.commodity_id("food"));
    available.push_back(0);
    engineering.push_back(0);
    main_work.push_back(0);
    used.push_back(0);
    commons_work.push_back(0);
    commons_assignment_present.push_back(0);
    assign_main.push_back(0);
    farm_assignments.emplace_back();
    snapshot_farms.emplace_back();
    saved_main_work.push_back(0);
}
double WorkAllocation::forecast_main_hours(Row actor, uint64_t turn) const {
    Row region = actor_regions.at(actor);
    if (prepared_turns[region] == turn) return assign_main[actor] ? main_work[actor] : 0;
    if (saved_allocation_turns[region] == turn) return saved_main_work[actor];
    return 1;
}
double WorkAllocation::farm_hours(Row farm) const {
    return farm_supplied_by_row.at(farm);
}
double WorkAllocation::assign_commons(const World& world, Row actor, double requested, uint64_t turn) {
    const Row region = actor_regions.at(actor);
    if (prepared_turns.at(region) != turn || withholds_work(world, actor)) return 0;
    commons_assignment_present[actor] = 1;
    const double available_for_activity = std::max(0.0, available[actor] - used[actor] + main_work[actor]);
    const double assigned = std::min(std::max(0.0, requested), available_for_activity);
    if (assigned <= 0) return 0;
    const double reclaimed_main = std::min(main_work[actor], assigned);
    main_work[actor] -= reclaimed_main;
    used[actor] += assigned - reclaimed_main;
    commons_work[actor] += assigned;
    return assigned;
}
void WorkAllocation::add_farm_assignment(Row actor, Row farm, double hours) {
    auto& assignments = farm_assignments.at(actor);
    auto found = std::find_if(assignments.begin(), assignments.end(),
        [&](const FarmAssignment& assignment) { return assignment.farm == farm; });
    if (found == assignments.end()) assignments.push_back({farm, hours});
    else found->hours += hours;
}
bool WorkAllocation::has_farm_assignment(Row actor, Row farm) const {
    const auto& assignments = farm_assignments.at(actor);
    return std::find_if(assignments.begin(), assignments.end(),
        [&](const FarmAssignment& assignment) { return assignment.farm == farm; }) != assignments.end();
}
double WorkAllocation::farm_assignment_hours(Row actor, Row farm) const {
    const auto& assignments = farm_assignments.at(actor);
    auto found = std::find_if(assignments.begin(), assignments.end(),
        [&](const FarmAssignment& assignment) { return assignment.farm == farm; });
    return found == assignments.end() ? 0 : found->hours;
}
void WorkAllocation::prepare(World& world, Funds& funds, const Nutrition& nutrition, const OccupationEntry& occupation,
                              const ActorOrder& order, Row region, uint64_t turn, BankSettlement* banks) {
    rows[region].clear();
    prepared_turns[region] = turn;
    for (Row actor = 0; actor < actor_regions.size(); ++actor)
        if (actor_regions[actor] == region) snapshot_farms[actor].clear();
    std::unordered_set<uint64_t> farm_operators;
    for (Row farm : world.farms.region_rows[region]) {
        if (world.farms.area[farm] > 0.0)
            farm_operators.insert(world.farms.operator_ids[farm]);
    }
    const Row food_good = world.commodity_id("food");
    auto family_helper_parent = [&](Row actor, double age) -> Row {
        if (age < 8.0 || world.has_actor_role(actor, TraderRole) || world.actors.employers[actor] != missing)
            return missing;
        if (world.actors.outputs[actor] != food_good) return missing;
        if (farm_operators.count(world.actors.ids[actor])) return missing;
        Row parent = world.actors.parent_slots[actor];
        if (parent == missing || !human[parent] || !world.actors.alive[parent]
                || world.actors.regions[parent] != region)
            return missing;
        return farm_operators.count(world.actors.ids[parent]) ? parent : missing;
    };
    std::vector<Row> eligible;
    std::unordered_map<Row, Row> helper_parent_map;
    std::unordered_set<Row> child_helpers;
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i];
        commons_work[actor] = 0;
        commons_assignment_present[actor] = 0;
        const double born = world.actors.birth_round[actor];
        double elapsed = std::max(0.0, double(turn) - born);
        double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
            : born < 0 ? double(turn) - born : (world.actors.founding_age_offset[actor] > 0
                ? world.actors.founding_age_offset[actor] : 22) + elapsed;
        if (!human[actor] || excluded[actor]) continue;
        Row helper_parent = family_helper_parent(actor, age);
        if (helper_parent != missing) helper_parent_map[actor] = helper_parent;
        bool is_child_helper = false;
        if (age < 14) {
            if (helper_parent == missing) continue;
            is_child_helper = true;
            child_helpers.insert(actor);
        }
        double capacity = std::clamp(world.regions.workday_cap[region] / 8, 0.0, 1.0);
        capacity *= std::max(0.0, 1 - std::min(1.0, world.actors.health_attrition[actor] * .25));
        capacity *= std::max(.5, 1 / (1 + .2 * std::max(0.0, nutrition.hunger(actor))));
        if (world.actors.subsistence_arrival_turn[actor] == turn)
            capacity = std::max(0.0, capacity - world.actors.subsistence_travel_work[actor]);
        if (is_child_helper) capacity *= 0.5;
        available[actor] = capacity;
        engineering[actor] = is_child_helper ? 0.0 : std::min(std::max(0.0,
            world.actors.engineering_work_turn[actor] == turn ? world.actors.engineering_work_share[actor] : 0), capacity);
        farm_assignments[actor].clear();
        assign_main[actor] = 0;
        main_work[actor] = 0;
        used[actor] = engineering[actor];
        rows[region].push_back(actor);
        eligible.push_back(actor);
    }

    // Match Python's work_allocation.finish ordering: farm operations are
    // offered to people by stable actor ID before residual hours become
    // ordinary profession work. Farm keys retain their graph insertion order.
    std::sort(eligible.begin(), eligible.end(), [&](Row a, Row b) {
        return world.actors.ids[a] < world.actors.ids[b];
    });
    struct FarmNeed { Row farm; std::string key; Row operator_row; Row employer_row; double requested; double supplied = 0; };
    struct SeasonalOrder { size_t farm; Row payer; double rate; double quantity; size_t record; double delivered = 0; };
    std::vector<FarmNeed> needs;
    std::vector<SeasonalOrder> seasonal_orders;
    Row region_object = world.regions.objects[region];
    if (farm_supplied_by_row.size() < world.farms.objects.size())
        farm_supplied_by_row.resize(world.farms.objects.size(), 0);
    for (Row farm : world.farms.region_rows[region]) farm_supplied_by_row[farm] = 0;
    if (world.production_enabled) {
        const uint32_t phase = uint32_t((turn + world.regions.seasonal_phase_offset[region]) % 10);
        const bool active_stage = phase < 8;
        for (Row farm : world.farms.region_rows[region]) {
            const std::string& key = world.farms.key_names[farm];
            if (!world.farms.crop_present[farm] || world.farms.crop_closed[farm] || !active_stage) continue;
            Row operator_row = world.farms.operators[farm];
            if (operator_row == missing) continue;
            Row employer_row = world.farms.employers[farm];
            const Row producer = employer_row == missing ? operator_row : employer_row;
            const double area = world.farms.crop_planted_area[farm];
            double stage_rem = 0.0;
            if (phase < 2)
                stage_rem = std::max(0.0, area - world.farms.crop_sow_work[farm]) / double(2 - phase);
            else if (phase < 6)
                stage_rem = std::max(0.0, area * 2.0 - world.farms.crop_tend_work[farm]) / double(6 - phase);
            else
                stage_rem = std::max(0.0, area * 1.5 - world.farms.crop_harvest_work[farm]) / double(8 - phase);
            needs.push_back({farm, key, operator_row, employer_row,
                             stage_rem / crop_work_productivity(world, region, producer, phase, area)});
        }
    }
    for (Row farm : world.farms.region_rows[region]) {
        const Row operator_row = world.farms.operators[farm];
        if (operator_row == missing || world.actors.regions[operator_row] != region) continue;
        snapshot_farms[operator_row].push_back(farm);
        for (const auto& [helper, hparent] : helper_parent_map) {
            if (hparent == operator_row && helper != operator_row)
                snapshot_farms[helper].push_back(farm);
        }
        const Row employer_row = world.farms.employers[farm];
        if (employer_row == missing || !world.farms.employer_present[farm]
                || world.farms.employer_is_null[farm]) continue;
        for (Row employee = 0; employee < world.actors.ids.size(); ++employee) {
            if (employee != operator_row && world.actors.regions[employee] == region
                    && world.actors.employers[employee] == employer_row)
                snapshot_farms[employee].push_back(farm);
        }
    }
    const uint32_t current_phase = uint32_t((turn + world.regions.seasonal_phase_offset[region]) % 10);
    const bool is_tend = current_phase >= 2 && current_phase < 6;
    for (Row actor : eligible) {
        if (withholds_work(world, actor)) continue;
        auto hp_it = helper_parent_map.find(actor);
        const Row helper_parent = hp_it == helper_parent_map.end() ? missing : hp_it->second;
        for (auto& farm : needs) {
            const bool is_helper_on_farm = helper_parent != missing && farm.operator_row == helper_parent;
            const bool operates = farm.operator_row == actor
                || (farm.employer_row != missing && world.actors.employers[actor] == farm.employer_row)
                || is_helper_on_farm;
            const double target_work = farm.requested * (is_tend && is_helper_on_farm ? 1.5 : 1.0);
            if (!operates || farm.supplied >= target_work) continue;
            const double supply = std::min(target_work - farm.supplied,
                                           std::max(0.0, available[actor] - used[actor]));
            if (supply <= 0) continue;
            farm.supplied += supply;
            used[actor] += supply;
            add_farm_assignment(actor, farm.farm, supply);
            farm_supplied_by_row[farm.farm] += supply;
        }
    }
    if (world.production_enabled && !needs.empty()) {
        const Row food_recipe = production_detail::recipe_for(world, region, "food");
        const double food_price = std::max(0.01, production_detail::recipe_number(world, food_recipe, "price"));
        const double rate = std::max(1.0, 4.0 * food_price);
        const Row bank = (banks != nullptr && region < world.regions.banks.size()) ? world.regions.banks[region] : missing;
        Row cy_node = world.attribute(region_object, "crop_yield_per_area");
        const double crop_yield = (cy_node != missing && !world.source.is_null(cy_node)) ? world.source.numeric(cy_node) : 120.0;
        const double soil_fert = std::max(0.1, world.regions.soil_fertility[region]);
        for (size_t i = 0; i < needs.size(); ++i) {
            const auto& need = needs[i];
            const double shortfall = std::max(0.0, need.requested - need.supplied);
            if (shortfall <= 0.001 || rate <= 0) continue;
            const Row payer = need.employer_row == missing ? need.operator_row : need.employer_row;
            double payroll = 0;
            for (Row employee = 0; employee < world.actors.ids.size(); ++employee) {
                if (!world.actors.alive[employee] || world.actors.employers[employee] != payer) continue;
                if (world.actors.wage_present[employee]) payroll += std::max(0.0, world.actors.wage[employee]);
            }
            const Row payer_account = funds.bind(world.actors.objects[payer]);
            double available_cash = std::max(0.0, funds.cash(payer_account) - payroll);
            const double needed_cash = shortfall * rate;
            if (available_cash < needed_cash && bank != missing && banks != nullptr) {
                const double lcap = banks->lending_capacity(bank);
                if (lcap > 0.0) {
                    const double loan_rate = banks->loan_rate(bank);
                    const double marginal_value = shortfall * (crop_yield / 1.5) * soil_fert * food_price;
                    if (marginal_value >= needed_cash * (1.0 + loan_rate)) {
                        const double borrow_amt = std::min(needed_cash - available_cash, lcap);
                        if (borrow_amt > 0.01) {
                            banks->issue_loan(world, bank, world.actors.objects[payer], borrow_amt, borrow_amt, turn, region);
                            available_cash = std::max(0.0, funds.cash(payer_account) - payroll);
                        }
                    }
                }
            }
            const double quantity = std::min(shortfall, available_cash / std::max(.01, rate));
            if (quantity <= 0.001) continue;

            Regions::SeasonalWorkOrder record;
            record.farm_id = world.farms.ids[need.farm];
            record.turn = turn;
            record.payer_id = world.actors.ids[payer];
            record.pay_rate = rate;
            record.quantity = quantity;
            auto& records = world.regions.seasonal_work_order_records[region];
            const size_t record_row = records.size();
            records.push_back(std::move(record));
            seasonal_orders.push_back({i, payer, rate, quantity, record_row, 0});
        }
    }

    // Paid seasonal crop labor is offered after the operator and their staff
    // have used the work allocated to their own farms.
    for (auto& offer : seasonal_orders) {
        auto& farm = needs[offer.farm];
        double remaining = std::min(offer.quantity, std::max(0.0, farm.requested - farm.supplied));
        for (Row actor : eligible) {
            if (remaining <= 0) break;
            if (child_helpers.count(actor) || world.actors.employers[actor] != missing || withholds_work(world, actor)) continue;
            const double supplied = std::min(remaining, std::max(0.0, available[actor] - used[actor]));
            if (supplied <= 0) continue;
            remaining -= supplied;
            farm.supplied += supplied;
            used[actor] += supplied;
            offer.delivered += supplied;
            add_farm_assignment(actor, farm.farm, supplied);
            farm_supplied_by_row[farm.farm] += supplied;
            const double payment = supplied * offer.rate;
            funds.change(funds.bind(world.actors.objects[offer.payer]), -payment);
            funds.change(funds.bind(world.actors.objects[actor]), payment);
            EconomicEvent event{};
            event.kind = "wage";
            event.turn = turn;
            event.payer = world.actors.ids[offer.payer];
            event.recipient = world.actors.ids[actor];
            event.amount = payment;
            event.detail = economic_event_detail(world, {
                {"activity", world.source.add_text("seasonal_farm_work")},
                {"farm_id", world.source.add_text(world.farms.ids[farm.farm])}
            });
            record_economic_event(world, region_object, event);
        }
        auto& record = world.regions.seasonal_work_order_records[region][offer.record];
        record.delivered = offer.delivered;
        record.completed = true;
    }
    // Flexible in-kind food-wage fallback (1-4 food per work unit) for cash-poor
    // farmers who still have unmet farm work shortfalls.
    if (world.production_enabled && !needs.empty()) {
        for (auto& farm : needs) {
            const double shortfall = std::max(0.0, farm.requested - farm.supplied);
            if (shortfall <= 0.001) continue;
            const Row payer = farm.employer_row == missing ? farm.operator_row : farm.employer_row;
            auto& payer_food = world.actors.inventory[world.actors.inventory_offsets[payer] + food_good];
            const double food_surplus = std::max(0.0, payer_food - 4.0);
            if (food_surplus < 0.5) continue;
            const double food_rate = std::clamp(food_surplus / shortfall, 1.0, 4.0);
            double remaining = std::min(shortfall, food_surplus / food_rate);
            for (Row actor : eligible) {
                if (remaining <= 0.001) break;
                if (actor == payer || child_helpers.count(actor)
                        || world.actors.employers[actor] != missing || withholds_work(world, actor)) continue;
                const double supplied = std::min(remaining, std::max(0.0, available[actor] - used[actor]));
                if (supplied <= 0) continue;
                const double food_pay = supplied * food_rate;
                payer_food = std::max(0.0, payer_food - food_pay);
                world.actors.inventory[world.actors.inventory_offsets[actor] + food_good] += food_pay;
                remaining -= supplied;
                farm.supplied += supplied;
                used[actor] += supplied;
                add_farm_assignment(actor, farm.farm, supplied);
                farm_supplied_by_row[farm.farm] += supplied;
            }
        }
    }
    for (Row actor : eligible) {
        if (child_helpers.count(actor)) {
            assign_main[actor] = 0;
            main_work[actor] = 0;
            continue;
        }
        const Row emp = world.actors.employers[actor];
        const Row prod = emp == missing ? actor : emp;
        bool food = world.actor_output(prod) == food_good;
        if (emp == missing && world.has_actor_role(actor, NativeChildRole) && !has_primary[actor]
                && !occupation.entered_primary(actor)) food = false;
        assign_main[actor] = !food && !withholds_work(world, actor);
        main_work[actor] = assign_main[actor]
            ? std::max(0.0, available[actor] - used[actor]) : 0;
        used[actor] += main_work[actor];
    }
}
}
