#include "work_allocation.hpp"
#include "farm_rules.hpp"
#include "economic_ledger.hpp"
#include "production_helpers.hpp"
#include <algorithm>
#include <string_view>

namespace coc {
namespace {
double scalar(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
uint64_t clock(const World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? UINT64_MAX : world.source.integer(value);
}
}
WorkAllocation::WorkAllocation(const World& world) {
    auto& source = world.source;
    for (Row object : world.regions.objects) workday.push_back(scalar(world, object, "workday_cap", 8));
    rows.resize(workday.size());
    prepared_turns.resize(workday.size(), UINT64_MAX);
    farm_operators.resize(workday.size());
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) append_actor(world, actor);
    available.resize(human.size()); engineering.resize(human.size());
    main_work.resize(human.size()); used.resize(human.size()); assign_main.resize(human.size());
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
    return world.actor_work_withheld(actor) || pollution_withheld.at(actor);
}
void WorkAllocation::append_actor(const World& world, Row actor) {
    if (actor != human.size()) throw std::runtime_error("Work allocation actors must append in slot order");
    actors_by_id.emplace(world.actors.ids[actor], actor);
    actor_regions.push_back(world.actors.regions[actor]);
    Row object = world.actors.objects[actor];
    human.push_back(world.actors.alive[actor] && !world.flag(object, "is_corporation") && !world.flag(object, "is_government"));
    excluded.push_back(world.flag(object, "military_unit_id") || world.flag(object, "in_workhouse"));
    pollution_withheld.push_back(false);
    birth.push_back(scalar(world, object, "birth_round"));
    founding_age.push_back(scalar(world, object, "founding_age_offset"));
    health.push_back(scalar(world, object, "health_attrition"));
    engineering_share.push_back(scalar(world, object, "engineering_work_share"));
    travel.push_back(scalar(world, object, "subsistence_travel_work", .5));
    engineering_turn.push_back(clock(world, object, "engineering_work_turn"));
    arrival_turn.push_back(clock(world, object, "subsistence_arrival_turn"));
    has_primary.push_back(!world.source.is_null(world.field(object, "primary_livelihood")));
    Row employer = world.actors.employers[actor];
    Row producer = employer == missing ? object : world.actors.objects[employer];
    food_profession.push_back(world.source.string(world.source.field(world.field(producer, "output"), "name")) == "food");
    Row pollution = world.attribute(world.regions.objects[world.actors.regions[actor]], "pollution_revolt_ids");
    if (pollution != missing) {
        Row items = world.source.field(world.resolve(pollution), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
            if (world.source.integer(world.source.child(items, i)) == world.actors.ids[actor]) pollution_withheld.back() = true;
    }
    available.push_back(0);
    engineering.push_back(0);
    main_work.push_back(0);
    used.push_back(0);
    assign_main.push_back(0);
    farm_assignments.emplace_back();
    saved_main_work.push_back(0);
}
double WorkAllocation::forecast_main_hours(Row actor, uint64_t turn) const {
    Row region = actor_regions.at(actor);
    if (prepared_turns[region] == turn) return assign_main[actor] ? main_work[actor] : 0;
    if (saved_allocation_turns[region] == turn) return saved_main_work[actor];
    return 1;
}
double WorkAllocation::farm_hours(Row region, std::string_view farm_id) const {
    double total = 0;
    for (Row actor : rows.at(region)) {
        auto found = farm_assignments[actor].find(std::string(farm_id));
        if (found != farm_assignments[actor].end()) total += found->second;
    }
    return total;
}
void WorkAllocation::prepare(World& world, Funds& funds, const Nutrition& nutrition, const OccupationEntry& occupation,
                              const ActorOrder& order, Row region, uint64_t turn) {
    rows[region].clear();
    prepared_turns[region] = turn;
    std::vector<Row> eligible;
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i];
        double elapsed = std::max(0.0, turn - birth[actor]);
        double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
            : birth[actor] < 0 ? turn - birth[actor] : (founding_age[actor] > 0 ? founding_age[actor] : 22) + elapsed;
        if (!human[actor] || excluded[actor] || age < 14) continue;
        double capacity = std::clamp(workday[region] / 8, 0.0, 1.0);
        capacity *= std::max(0.0, 1 - std::min(1.0, health[actor] * .25));
        capacity *= std::max(.5, 1 / (1 + .2 * std::max(0.0, nutrition.hunger(actor))));
        if (arrival_turn[actor] == turn) capacity = std::max(0.0, capacity - travel[actor]);
        available[actor] = capacity;
        engineering[actor] = std::min(std::max(0.0, engineering_turn[actor] == turn ? engineering_share[actor] : 0), capacity);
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
    struct FarmNeed { Row key; Row operator_row; Row employer_row; double requested; double supplied = 0; };
    struct SeasonalOrder { size_t farm; Row payer; double rate; double quantity; Row record; double delivered = 0; };
    std::vector<FarmNeed> needs;
    std::vector<SeasonalOrder> seasonal_orders;
    Row region_object = world.regions.objects[region];
    Row book = world.attribute(region_object, "farms");
    farm_operators[region].clear();
    if (book != missing && !world.source.is_null(book)) {
        Row keys = world.source.field(world.resolve(book), "insertion_keys");
        for (uint32_t i = 0; i < world.source.nodes[keys].count; ++i) {
            Row key = world.source.child(keys, i);
            Row farm = world.dictionary(book, world.source.string(key));
            auto operator_row = actors_by_id.find(world.source.integer(world.dictionary(farm, "operator_id")));
            if (operator_row != actors_by_id.end()) farm_operators[region][key] = operator_row->second;
        }
    }
    if (book != missing && world.production_enabled) {
        Row keys = world.source.field(world.resolve(book), "insertion_keys");
        uint64_t phase_offset = 0;
        Row offset = world.attribute(region_object, "seasonal_phase_offset");
        if (offset != missing && !world.source.is_null(offset))
            phase_offset = world.source.integer(offset);
        const uint32_t phase = uint32_t((turn + phase_offset) % 10);
        const double work_per_area = phase < 2 ? .5 : phase >= 6 && phase < 8 ? .75
                                    : phase >= 2 && phase < 6 ? .5 : 0;
        for (uint32_t i = 0; i < world.source.nodes[keys].count; ++i) {
            Row key = world.source.child(keys, i);
            Row farm = world.dictionary(book, world.source.string(key));
            Row crop = world.dictionary_find(farm, "crop");
            if (crop == missing || world.source.is_null(crop) || !work_per_area) continue;
            Row closed = world.dictionary_find(crop, "closed");
            if (closed != missing && world.source.nodes[closed].tag == 't') continue;
            Row area = world.dictionary_find(crop, "planted_area");
            if (area == missing) continue;
            auto op = actors_by_id.find(world.source.integer(world.dictionary(farm, "operator_id")));
            if (op == actors_by_id.end()) continue;
            Row operator_row = op->second;
            Row employer_row = missing;
            Row employer_id = world.dictionary_find(farm, "employer_id");
            if (employer_id != missing && !world.source.is_null(employer_id)) {
                auto employer = actors_by_id.find(world.source.integer(employer_id));
                if (employer != actors_by_id.end()) employer_row = employer->second;
            }
            const Row producer = employer_row == missing ? operator_row : employer_row;
            needs.push_back({key, operator_row, employer_row,
                             world.source.numeric(area) * work_per_area
                                / crop_work_productivity(world, region, producer, phase)});
        }
    }
    for (Row actor : eligible) {
        if (withholds_work(world, actor)) continue;
        for (auto& farm : needs) {
            const bool operates = farm.operator_row == actor ||
                (farm.employer_row != missing && world.actors.employers[actor] == farm.employer_row);
            if (!operates || farm.supplied >= farm.requested) continue;
            const double supply = std::min(farm.requested - farm.supplied,
                                           std::max(0.0, available[actor] - used[actor]));
            if (supply <= 0) continue;
            farm.supplied += supply;
            used[actor] += supply;
            farm_assignments[actor][std::string(world.source.string(farm.key))] += supply;
        }
    }
    if (world.production_enabled && !needs.empty()) {
        const Row food_recipe = production_detail::recipe_for(world, region, "food");
        const Row wood_recipe = production_detail::recipe_for(world, region, "wood");
        const double food_price = production_detail::recipe_number(world, food_recipe, "price");
        const double wood_price = production_detail::recipe_number(world, wood_recipe, "price");
        const double rate = (4 * food_price + .5 * wood_price) * 10 / 4.5;
        Row orders = world.attribute(region_object, "seasonal_work_orders");
        if (orders == missing || world.source.is_null(orders)) {
            orders = world.new_list({});
            world.set_attribute(region_object, "seasonal_work_orders", orders);
        }
        Row order_items = world.source.field(world.resolve(orders), "items");
        for (size_t i = 0; i < needs.size(); ++i) {
            const auto& need = needs[i];
            if (need.requested <= 0 || rate <= 0) continue;
            const Row payer = need.employer_row == missing ? need.operator_row : need.employer_row;
            double payroll = 0;
            for (Row employee = 0; employee < world.actors.ids.size(); ++employee) {
                if (!world.actors.alive[employee] || world.actors.employers[employee] != payer) continue;
                Row wage = world.attribute(world.actors.objects[employee], "wage");
                if (wage != missing && !world.source.is_null(wage))
                    payroll += std::max(0.0, world.source.numeric(wage));
            }
            const Row payer_account = funds.bind(world.actors.objects[payer]);
            const double available_cash = std::max(0.0, funds.cash(payer_account) - payroll);
            if (available_cash <= 0) continue;
            const double quantity = std::min(need.requested, available_cash / std::max(.01, rate));
            if (quantity <= 0) continue;

            Row farm = world.dictionary(book, world.source.string(need.key));
            Row record = world.new_dictionary();
            world.dictionary_put(record, "turn", world.source.add_integer(turn));
            world.dictionary_put(record, "program_id", world.source.add_null());
            world.dictionary_put(record, "farm_id", world.dictionary(farm, "id"));
            world.dictionary_put(record, "payer_id", world.source.add_integer(world.actors.ids[payer]));
            world.dictionary_put(record, "pay_rate", world.source.add_number(rate));
            world.dictionary_put(record, "quantity", world.source.add_number(quantity));
            world.dictionary_put(record, "delivered", world.source.add_number(0));
            world.dictionary_put(record, "completed", world.source.add_boolean(false));
            world.source.append_child(order_items, world.reference(record));
            seasonal_orders.push_back({i, payer, rate, quantity, record, 0});
        }
    }

    // Paid seasonal crop labor is offered after the operator and their staff
    // have used the work allocated to their own farms.
    for (auto& offer : seasonal_orders) {
        auto& farm = needs[offer.farm];
        double remaining = std::min(offer.quantity, std::max(0.0, farm.requested - farm.supplied));
        for (Row actor : eligible) {
            if (remaining <= 0) break;
            if (world.actors.employers[actor] != missing || withholds_work(world, actor)) continue;
            const double supplied = std::min(remaining, std::max(0.0, available[actor] - used[actor]));
            if (supplied <= 0) continue;
            remaining -= supplied;
            farm.supplied += supplied;
            used[actor] += supplied;
            offer.delivered += supplied;
            farm_assignments[actor][std::string(world.source.string(farm.key))] += supplied;
            const double payment = supplied * offer.rate;
            funds.change(funds.bind(world.actors.objects[offer.payer]), -payment);
            funds.change(funds.bind(world.actors.objects[actor]), payment);
            EconomicEvent event{};
            event.kind = "wage";
            event.turn = turn;
            event.payer = world.actors.ids[offer.payer];
            event.recipient = world.actors.ids[actor];
            event.amount = payment;
            Row farm_record = world.dictionary(book, world.source.string(farm.key));
            event.detail = economic_event_detail(world, {
                {"activity", world.source.add_text("seasonal_farm_work")},
                {"farm_id", world.dictionary(farm_record, "id")}
            });
            record_economic_event(world, region_object, event);
        }
        Row delivered = world.dictionary_find(offer.record, "delivered");
        world.source.set_number(delivered, offer.delivered);
        Row completed = world.dictionary_find(offer.record, "completed");
        world.source.nodes[completed].tag = 't';
    }
    for (Row actor : eligible) {
        bool food = food_profession[actor];
        if (world.actors.employers[actor] == missing && world.has_actor_role(actor, NativeChildRole) && !has_primary[actor]
                && !occupation.entered_primary(actor)) food = false;
        assign_main[actor] = !food && !withholds_work(world, actor);
        main_work[actor] = assign_main[actor]
            ? std::max(0.0, available[actor] - used[actor]) : 0;
        used[actor] += main_work[actor];
    }
}
}
