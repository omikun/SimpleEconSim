#include "actor_turn_trace.hpp"
#include <algorithm>

namespace coc {
ActorTurnTrace::ActorTurnTrace(World& world) {
    outputs.resize(world.regions.objects.size());
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        Row object = world.regions.objects[region];
        Row value = world.attribute(object, "actor_turn_summaries");
        outputs[region] = value == missing ? world.new_list({}) : value;
    }
    opening.resize(world.actors.ids.size());
}
void ActorTurnTrace::append_actor(Row actor) {
    if (actor != opening.size()) throw std::runtime_error("Actor trace rows must append in slot order");
    opening.push_back({});
}
void ActorTurnTrace::begin(World& world, const BankSettlement& banks,
                           const Nutrition& nutrition, uint64_t) {
    active_at_begin.assign(world.actors.ids.size(), 0);
    for (Row actor : world.regions.actor_roster) active_at_begin[actor] = 1;
    std::vector<Row> actor_order(world.actors.ids.size());
    for (Row actor = 0; actor < actor_order.size(); ++actor) actor_order[actor] = actor;
    std::sort(actor_order.begin(), actor_order.end(), [&](Row a, Row b) { return world.actors.ids[a] < world.actors.ids[b]; });
    for (Row actor : actor_order) {
        if (!active_at_begin[actor]) continue;
        Row region = world.actors.regions[actor];
        Row debt = world.attribute(world.actors.objects[actor], "company_debt");
        opening[actor] = {world.actors.cash[actor], banks.deposit_balance(world.regions.banks[region], world.actors.objects[actor]),
            nutrition.food_units(world,actor), debt == missing ? 0 : world.source.numeric(debt),
            nutrition.hunger(actor), nutrition.reserve(actor)};
    }
}
void ActorTurnTrace::save(World& world, const BankSettlement& banks,
                          const Nutrition& nutrition, const WorkAllocation& work,
                          uint64_t turn, RecordWriter& evidence) {
    auto& source = world.source;
    std::vector<Row> actor_order(world.actors.ids.size());
    for (Row actor = 0; actor < actor_order.size(); ++actor) actor_order[actor] = actor;
    std::sort(actor_order.begin(), actor_order.end(), [&](Row a, Row b) {
        if (world.actors.regions[a] != world.actors.regions[b]) return world.actors.regions[a] < world.actors.regions[b];
        return world.actors.ids[a] < world.actors.ids[b];
    });
    for (Row actor : actor_order) {
        if (actor >= active_at_begin.size() || !active_at_begin[actor]) continue;
        Row object = world.actors.objects[actor], region = world.actors.regions[actor];
        const auto& start = opening[actor];
        double food = nutrition.food_units(world,actor);
        double deposit = banks.deposit_balance(world.regions.banks[region], object);
        Row row = source.add_collection('o', {});
        auto number = [&](std::string_view key, double value) { world.source.put(row, key, source.add_number(value)); };
        auto integer = [&](std::string_view key, uint64_t value) { Row n=source.add_number(0); source.set_integer(n,value); world.source.put(row,key,n); };
        auto text = [&](std::string_view key, std::string_view value) { world.source.put(row,key,source.add_text(value)); };
        integer("turn", turn); integer("actor_id", world.actors.ids[actor]);
        text("type", world.flag(object,"is_corporation") ? "corporation" : world.flag(object,"is_government") ? "government" : "agent");
        Row name = world.attribute(object,"display_name");
        if (name == missing) name = world.attribute(object,"company_name");
        if (name != missing) world.source.put(row,"actor_name",name);
        Row output = world.attribute(object,"output");
        if (output != missing) world.source.put(row,"output",output);
        number("opening_cash",start.cash); number("closing_cash",world.actors.cash[actor]);
        number("cash_delta",world.actors.cash[actor]-start.cash);
        number("opening_deposit",start.deposit); number("closing_deposit",deposit);
        number("opening_food",start.food); number("closing_food",food); number("food_delta",food-start.food);
        number("food_eaten",nutrition.calories_eaten(actor)/500.0);
        number("hunger_before",start.hunger); number("hunger_after",nutrition.hunger(actor));
        number("energy_before",start.reserve); number("energy_after",nutrition.reserve(actor));
        number("opening_company_debt",start.company_debt);
        Row debt = world.attribute(object,"company_debt");
        number("closing_company_debt",debt == missing ? 0 : source.numeric(debt));
        number("work_available",work.available_hours(actor)); number("engineering_hours",work.engineering_hours(actor));
        number("main_work_hours",work.main_hours(actor));
        Row rows = source.field(world.resolve(outputs[region]),"items");
        if (source.nodes[rows].count >= 600) source.drop_first_child(rows);
        source.append_child(rows, world.reference(world.new_instance("builtins.dict",row)));
        world.set_attribute(world.regions.objects[region],"actor_turn_summaries",outputs[region]);
        evidence << "{\"turn\":" << turn << ",\"kind\":\"actor_turn_summary\",\"actor_id\":" << world.actors.ids[actor]
            << ",\"type\":\"" << (world.flag(object,"is_corporation") ? "corporation" : world.flag(object,"is_government") ? "government" : "agent")
            << "\",\"cash_open\":" << start.cash << ",\"cash_close\":" << world.actors.cash[actor]
            << ",\"cash_delta\":" << world.actors.cash[actor]-start.cash
            << ",\"deposit_open\":" << start.deposit << ",\"deposit_close\":" << deposit
            << ",\"food_open\":" << start.food << ",\"food_close\":" << food
            << ",\"food_delta\":" << food-start.food
            << ",\"food_eaten\":" << nutrition.calories_eaten(actor)/500.0
            << ",\"hunger_before\":" << start.hunger << ",\"hunger_after\":" << nutrition.hunger(actor)
            << ",\"energy_before\":" << start.reserve << ",\"energy_after\":" << nutrition.reserve(actor)
            << ",\"company_debt_open\":" << start.company_debt
            << ",\"company_debt_close\":" << (debt == missing ? 0 : source.numeric(debt))
            << ",\"work_available\":" << work.available_hours(actor)
            << ",\"engineering_hours\":" << work.engineering_hours(actor)
            << ",\"main_work_hours\":" << work.main_hours(actor) << "}\n";
    }
}
}
