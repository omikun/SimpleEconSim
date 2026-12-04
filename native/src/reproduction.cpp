#include "reproduction.hpp"
#include "crop_production.hpp"
#include "economic_ledger.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace coc {
namespace {
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    const Row region = world.region_row(object);
    if (region != missing) {
        if (name == "cost_of_living") return world.region_opening_value(region, RegionOpeningValue::CostOfLiving);
        if (name == "food_price") return world.region_opening_value(region, RegionOpeningValue::FoodPrice);
        if (name == "all_goods_price") return world.region_opening_value(region, RegionOpeningValue::AllGoodsPrice);
    }
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
bool truth(World& world, Row object, std::string_view name) {
    return world.flag(object, name);
}
void assign_number(World& world, Row object, std::string_view name, double value, bool floating = true) {
    world.set_attribute(object, name, floating ? world.source.add_number(value)
                                                : world.source.add_integer(int64_t(value)));
}
Row list_items(World& world, Row list) {
    return world.source.field(world.resolve(list), "items");
}
std::string_view enum_name(World& world, Row value) {
    value = world.resolve(value);
    if (world.source.nodes[value].tag == 's') return world.source.string(value);
    if (world.source.nodes[value].tag != 'o') return {};
    Row name = world.source.find(value, "name");
    return name == missing ? std::string_view{} : world.source.string(name);
}
Row list_field(World& world, Row object, std::string_view name) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? missing : list_items(world, value);
}
void inherit_customary_access(World& world, Row region, Row parent, Row child) {
    auto& source = world.source;
    const auto plot_id = world.attribute(parent, "assigned_plot_id");
    if (plot_id == missing || source.is_null(plot_id)) return;

    Row tenure = world.field(region, "tenure");
    Row plots = source.field(world.resolve(world.field(tenure, "plots")), "items");
    Row selected_plot = missing;
    for (uint32_t i = 0; i < source.nodes[plots].count; ++i) {
        Row plot = world.resolve(source.child(plots, i));
        Row id = world.field(plot, "plot_id");
        if (source.string(id) == source.string(plot_id)) { selected_plot = plot; break; }
    }
    if (selected_plot == missing || enum_name(world, world.field(selected_plot, "tenure")) == "ENCLOSED") return;

    Row tenant_list = list_field(world, selected_plot, "tenant_ids");
    if (tenant_list == missing) return;
    auto parent_id = source.integer(world.field(parent, "id"));
    auto child_id = source.integer(world.field(child, "id"));
    bool parent_is_tenant = false, child_is_tenant = false;
    for (uint32_t i = 0; i < source.nodes[tenant_list].count; ++i) {
        auto id = source.integer(source.child(tenant_list, i));
        parent_is_tenant |= id == parent_id;
        child_is_tenant |= id == child_id;
    }
    if (!parent_is_tenant) return;

    Row access = world.attribute(region, "access_rights");
    if (access == missing || source.is_null(access)) return;
    Row entries = source.field(world.resolve(access), "items");
    Row parent_rights = missing, child_rights = missing;
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row pair = source.child(entries, i), key = source.child(pair, 0);
        if (source.nodes[key].tag != 'i') continue;
        if (uint64_t(source.integer(key)) == parent_id) parent_rights = source.child(pair, 1);
        if (uint64_t(source.integer(key)) == child_id) child_rights = source.child(pair, 1);
    }
    if (parent_rights == missing || source.is_null(parent_rights)) return;

    Row inherited = world.new_list({});
    Row source_rights = source.field(world.resolve(parent_rights), "items");
    for (uint32_t i = 0; i < source.nodes[source_rights].count; ++i) {
        Row right = source.child(source_rights, i);
        Row right_plot = world.field(right, "plot_id");
        Row usable = world.field(right, "usable_share");
        if (right_plot == missing || source.string(right_plot) != source.string(plot_id)
                || usable == missing || source.numeric(usable) <= 0) continue;
        Row copy = world.resolve(world.clone_instance(right));
        world.set_attribute(copy, "person_id", source.add_integer(int64_t(child_id)));
        world.set_attribute(copy, "source", source.add_text("customary_inheritance"));
        source.append_child(list_items(world, inherited), world.reference(copy));
    }
    if (source.nodes[list_items(world, inherited)].count == 0) return;

    if (child_rights == missing) {
        Row key = source.add_integer(int64_t(child_id));
        Row map = world.resolve(access);
        source.append_child(source.field(map, "items"), source.add_collection('l', {key, inherited}));
        Row insertion_keys = source.field(map, "insertion_keys");
        if (insertion_keys != missing) source.append_child(insertion_keys, key);
    } else {
        Row pair = missing;
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row candidate = source.child(entries, i);
            Row key = source.child(candidate, 0);
            if (source.nodes[key].tag == 'i' && source.integer(key) == child_id) { pair = candidate; break; }
        }
        if (pair != missing) source.edges[source.nodes[pair].start + 1] = inherited;
    }
    if (!child_is_tenant) source.append_child(tenant_list, source.add_integer(int64_t(child_id)));
    world.set_attribute(child, "assigned_plot_id", source.add_text(source.string(plot_id)));
}
}

Reproduction::Reproduction(World& state, Random& generator, RandomCache& random_cache,
                           Nutrition& nutrition_state,
                           Funds& account_funds, BankSettlement& settlement, Wealth& values)
    : world(state), random(generator), cache(random_cache), nutrition(nutrition_state), funds(account_funds),
      banks(settlement), wealth(values), food(UINT32_MAX), template_agent(missing), id_counter(missing), next_id(0) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row item = world.source.child(goods, i);
        if (world.source.string(world.source.field(item, "name")) == "food")
            food = world.source.integer(world.source.field(item, "value"));
    }
    if (food == UINT32_MAX) throw std::runtime_error("Missing reproduction food commodity");
    Row extra = world.dictionary(world.graph_root(), "extra");
    template_agent = world.dictionary_find(extra, "native_agent_template");
    id_counter = world.dictionary_find(extra, "native_agent_id_counter");
    if (id_counter != missing && !world.source.is_null(id_counter)) next_id = world.source.integer(id_counter);
    for (uint64_t id : world.actors.ids) next_id = std::max(next_id, id + 1);
}

Row Reproduction::good_value(Row good) const {
    const auto name = enum_name(world, good);
    Row schema = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[schema].count; ++i) {
        Row entry = world.source.child(schema, i);
        if (world.source.string(world.source.field(entry, "name")) == name)
            return Row(world.source.integer(world.source.field(entry, "value")));
    }
    throw std::runtime_error("Unknown reproduction profession");
}

Row Reproduction::enum_value(std::string_view name) const {
    Row schema = world.source.field(world.source.root, "goods");
    for (Row region : world.regions.objects) {
        Row values = list_field(const_cast<World&>(world), region, "goods");
        if (values == missing) continue;
        for (uint32_t i = 0; i < world.source.nodes[values].count; ++i) {
            Row value = world.source.child(values, i);
            if (enum_name(const_cast<World&>(world), value) == name) return value;
        }
    }
    (void)schema;
    throw std::runtime_error("Missing profession enum: " + std::string(name));
}

void Reproduction::seed_traits(Row child, Row parent) {
    const bool founder = parent == missing || world.source.is_null(parent);
    static constexpr std::string_view identity_names[] = {"ethnicity", "religion", "politics"};
    static constexpr std::string_view identity_pools[][4] = {
        {"yoro", "kest", "veln", "omar"},
        {"sol", "luna", "terra", ""},
        {"conservative", "liberal", "populist", ""}};
    static constexpr uint32_t identity_sizes[] = {4, 3, 3};
    for (size_t i = 0; i < std::size(identity_names); ++i) {
        Row inherited = founder ? missing : world.attribute(parent, identity_names[i]);
        if (founder || inherited == missing || world.source.is_null(inherited) || random.uniform() < .02) {
            auto pick = random.below(identity_sizes[i]);
            world.set_attribute(child, identity_names[i], world.source.add_text(identity_pools[i][pick]));
        } else {
            world.set_attribute(child, identity_names[i], world.source.add_text(world.source.string(inherited)));
        }
    }
    static constexpr std::string_view traits[] = {"ambition", "loyalty", "charisma", "risk_tolerance",
        "productivity", "fertility", "religiousness"};
    for (auto name : traits) {
        double value = founder ? random.uniform()
                               : number(world, parent, name, .5) + random.gaussian() * .15;
        assign_number(world, child, name, std::clamp(value, 0.0, 1.0));
    }
    Row child_bigotry = world.attribute(child, "bigotry");
    Row parent_bigotry = founder ? missing : world.attribute(parent, "bigotry");
    if (parent_bigotry != missing && !world.source.is_null(parent_bigotry)) {
        Row entries = world.source.field(world.resolve(parent_bigotry), "items");
        for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
            Row entry = world.source.child(entries, i);
            Row group = world.source.child(entry, 0), animosity = world.source.child(entry, 1);
            double value = world.source.numeric(animosity) + random.gaussian() * .15;
            world.dictionary_put(child_bigotry, world.source.string(group), world.source.add_number(std::clamp(value, 0.0, 1.0)));
        }
    }
}

Row Reproduction::clone_agent_template(uint64_t& out_id) {
    if (template_agent == missing || world.source.is_null(template_agent))
        throw std::runtime_error("Native corporation founding requires native_agent_template in graph extra");
    Row ref = world.clone_instance(template_agent);
    out_id = next_id++;
    if (id_counter != missing) world.source.set_integer(id_counter, int64_t(next_id));
    return ref;
}

Row Reproduction::create_displaced_resident(Row region, Row nation, uint64_t turn, ActorOrder& order) {
    if (template_agent == missing)
        throw std::runtime_error("Native frontier displacement requires native_agent_template in graph extra");
    Row person_ref = world.clone_instance(template_agent);
    Row person = world.resolve(person_ref);
    const uint64_t id = next_id++;
    world.set_attribute(person, "id", world.source.add_integer(int64_t(id)));
    world.set_attribute(person, "birth_round", world.source.add_integer(int64_t(turn)));
    world.set_attribute(person, "is_native_child", world.source.add_boolean(false));
    seed_traits(person, missing);
    // The agent template's output is Goods.none; the commodity table omits
    // that sentinel, so leave the cloned enum object intact.
    world.set_attribute(person, "primary_livelihood", world.source.add_null());
    world.set_attribute(person, "livelihood_started_turn", world.source.add_integer(int64_t(turn)));
    world.set_attribute(person, "cash", world.source.add_integer(0));
    world.set_attribute(person, "is_homesteader", world.source.add_boolean(false));
    world.set_attribute(person, "homestead_since", world.source.add_null());
    world.set_attribute(person, "origin_nation", world.source.add_text(world.nations.names[nation]));
    world.set_attribute(person, "home_currency", world.source.add_text(world.nations.currencies[nation]));
    const Row bank = world.regions.banks[region];
    world.set_attribute(person, "_bank_ref", bank == missing ? world.source.add_null()
        : world.reference(world.bank_objects[bank]));
    Row inventory = world.attribute(person, "inventory");
    Row items = list_items(world, inventory);
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
        world.source.edges[world.source.nodes[items].start + i] = world.source.add_integer(0);
    world.set_attribute(person, "region", world.source.add_text(world.regions.names[region]));
    world.set_attribute(person, "social_class", world.source.add_text("dispossessed"));
    Row memory_ref = world.new_dictionary();
    world.set_attribute(person, "memory", memory_ref);
    Row eviction = world.new_list({});
    world.dictionary_put(memory_ref, "mem_eviction", eviction);
    world.source.append_child(list_items(world, eviction), world.source.add_number(1.0));
    Row agents = list_field(world, world.regions.objects[region], "agents");
    const Row reference = world.reference(person);
    world.source.append_child(agents, reference);
    order.record_appended(world, region, reference);
    if (id_counter != missing) world.source.set_integer(id_counter, int64_t(next_id));
    Row government = world.field(world.field(world.regions.objects[region], "_institutions"), "gov");
    if (government != missing && !world.source.is_null(government)) {
        Row citizens = world.attribute(world.resolve(government), "citizen_ids");
        if (citizens != missing && !world.source.is_null(citizens))
            world.source.append_child(list_items(world, citizens), world.source.add_integer(int64_t(id)));
    }
    return person_ref;
}

Row Reproduction::create_frontier_institution_agent(Row region, Row bank_object, Row nation,
                                                     uint64_t turn, bool government,
                                                     ActorOrder& order) {
    if (template_agent == missing)
        throw std::runtime_error("Native frontier foundation requires native_agent_template in graph extra");
    Row person = world.resolve(world.clone_instance(template_agent));
    const uint64_t id = next_id++;
    const std::string_view role = government ? "gov" : "food";
    const Row output = world.commodity_id(role);
    if (output == missing) throw std::runtime_error("Missing frontier institution commodity");
    world.set_attribute(person, "id", world.source.add_integer(int64_t(id)));
    world.set_attribute(person, "birth_round", world.source.add_integer(int64_t(government ? turn : 0)));
    world.set_attribute(person, "output", world.commodity_value(output));
    world.set_attribute(person, "cash", world.source.add_integer(0));
    world.set_attribute(person, "is_government", world.source.add_boolean(government));
    world.set_attribute(person, "is_charity", world.source.add_boolean(!government));
    world.set_attribute(person, "is_corporation", world.source.add_boolean(false));
    world.set_attribute(person, "is_homesteader", world.source.add_boolean(false));
    for (auto name : {"inventory", "inventory_export", "inventory_foreign", "inventory_transit", "cost_basis"}) {
        Row values = world.attribute(person, name);
        if (values == missing || world.source.is_null(values)) continue;
        Row items = list_items(world, values);
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i)
            world.source.edges[world.source.nodes[items].start + i] = world.source.add_integer(0);
    }
    if (government) {
        world.set_attribute(person, "region", world.source.add_text(world.regions.names[region]));
        world.set_attribute(person, "home_currency", world.source.add_text(world.nations.currencies[nation]));
        world.set_attribute(person, "_bank_ref", world.reference(bank_object));
        Row agents = list_field(world, world.regions.objects[region], "agents");
        Row person_ref = world.reference(person);
        world.source.append_child(agents, person_ref);
        order.record_appended(world, region, person_ref);
    }
    if (id_counter != missing) world.source.set_integer(id_counter, int64_t(next_id));
    return person;
}

Row Reproduction::create_child(Row region, Row parent, Row parent_row, uint64_t turn,
                               double cost_of_living, double wealth_value) {
    int stage = 0;
    try {
    if (template_agent == missing)
        throw std::runtime_error("Native population birth requires native_agent_template in graph extra");
    stage = 1;
    Row child_ref = world.clone_instance(template_agent);
    Row child = world.resolve(child_ref);
    Row region_object = world.regions.objects.at(region);
    const uint64_t id = next_id++;
    Row id_value = world.source.add_integer(int64_t(id));
    world.set_attribute(child, "id", id_value);
    world.set_attribute(child, "birth_round", world.source.add_integer(int64_t(turn)));
    world.set_attribute(child, "is_native_child", world.source.add_boolean(true));
    world.set_attribute(child, "calorie_need_kcal", world.source.add_number(1000.0));
    world.set_attribute(child, "parent", world.reference(parent));
    stage = 2;
    Row plot = world.attribute(parent, "assigned_plot_id");
    Row plot_copy = world.source.add_null();
    if (plot != missing && !world.source.is_null(plot)) {
        if (world.source.nodes[plot].tag == 's') plot_copy = world.source.add_text(world.source.string(plot));
        else plot_copy = plot;
    }
    world.set_attribute(child, "assigned_plot_id", plot_copy);
    for (auto name : {"origin_nation", "home_currency"}) {
        Row value = world.attribute(region_object, name);
        if (name == std::string_view("origin_nation") || value == missing || world.source.is_null(value))
            value = world.attribute(parent, name);
        if (value == missing || world.source.is_null(value)) world.set_attribute(child, name, world.source.add_null());
        else world.set_attribute(child, name, world.source.add_text(world.source.string(value)));
    }
    Row bank_index = world.regions.banks[region];
    Row parent_bank = world.attribute(parent, "_bank_ref");
    if (parent_bank == missing || world.source.is_null(parent_bank))
        world.set_attribute(child, "_bank_ref", bank_index == missing ? world.source.add_null()
                                              : world.reference(world.bank_objects[bank_index]));
    else world.set_attribute(child, "_bank_ref", world.reference(world.resolve(parent_bank)));
    Row region_name = world.attribute(region_object, "name");
    Row parent_region = world.attribute(parent, "region");
    if (parent_region != missing && !world.source.is_null(parent_region)) region_name = parent_region;
    world.set_attribute(child, "region", region_name == missing ? world.source.add_null()
                                               : world.source.add_text(world.source.string(region_name)));
    seed_traits(child, parent);

    stage = 3;
    Row descendants = world.attribute(parent, "descendants");
    if (descendants == missing || world.source.is_null(descendants)) {
        descendants = world.new_list({});
        world.set_attribute(parent, "descendants", descendants);
    }
    world.source.append_child(list_items(world, descendants), world.reference(child));
    Row institutions = world.field(region_object, "_institutions");
    Row government = world.field(institutions, "gov");
    Row citizen_government = world.government_for_actor(parent);
    if (citizen_government != missing) government = world.reference(citizen_government);
    if (!world.source.is_null(government)) {
        Row citizens = world.attribute(government, "citizen_ids");
        if (citizens != missing && !world.source.is_null(citizens))
            world.source.append_child(list_items(world, citizens), world.source.add_integer(int64_t(id)));
    }

    const double food_before = nutrition.food_units(world, parent_row);
    const double food_given = std::min(1.0, food_before);
    nutrition.consume_food(world, parent_row, food_given);

    Row output = missing;
    stage = 4;
    // Match handle_reproduction's first-empty-profession rule. Goods are
    // visited in the canonical enum order, and Python counts every current
    // region agent (including agents marked dead but not yet removed).
    Row goods = world.attribute(region_object, "goods");
    Row good_items = world.source.field(world.resolve(goods), "items");
    const auto region_begin = world.regions.actor_offsets[region];
    const auto region_end = world.regions.actor_offsets[region + 1];
    for (uint32_t i = 0; i < world.source.nodes[good_items].count; ++i) {
        Row good = world.source.child(good_items, i);
        const auto name = enum_name(world, good);
        if (name == "gov") continue;
        bool present = false;
        for (Row position = region_begin; position < region_end; ++position) {
            Row actor = world.regions.actor_roster[position];
            if (world.actor_output_name(actor) == name) {
                present = true;
                break;
            }
        }
        if (!present) {
            output = good;
            break;
        }
    }
    if (output == missing) {
        Row demand = world.attribute(region_object, "most_demand");
        if (demand == missing || world.source.is_null(demand)) demand = world.field(parent, "output");
        output = demand;
        if (enum_name(world, output) == "food" || cache.uniform() < .5)
            output = world.field(parent, "output");
    }
    const auto output_name = enum_name(world, output);
    Row recipe = world.region_recipe(world.region_row(region_object), world.commodity_id(output_name));
    Row production = world.attribute(region_object, "production_log");
    if (production == missing || world.source.nodes[world.resolve(production)].tag != 'o')
        throw std::runtime_error("production_log is not a dictionary (tag " + std::string(1,
            production == missing ? '?' : world.source.nodes[world.resolve(production)].tag) + ")");
    Row production_items = world.source.field(world.resolve(production), "items");
    double last_production = 0;
    for (uint32_t i = 0; i < world.source.nodes[production_items].count; ++i) {
        Row entry = world.source.child(production_items, i);
        if (enum_name(world, world.source.child(entry, 0)) != output_name) continue;
        Row series = world.source.child(entry, 1);
        Row resolved_series = world.resolve(series);
        if (world.source.nodes[resolved_series].tag != 'l'
                && world.source.nodes[resolved_series].tag != 'o')
            throw std::runtime_error("unexpected production series node tag");
        Row values = world.source.nodes[resolved_series].tag == 'l'
            ? resolved_series : list_items(world, series);
        if (world.source.nodes[values].count)
            last_production = world.source.numeric(world.source.child(values, world.source.nodes[values].count - 1));
        break;
    }
    if (output_name != "gov" && recipe != missing) {
        Row maximum = world.dictionary_find(recipe, "maxtotalprod");
        if (maximum != missing && world.source.numeric(maximum) + 5 <= last_production)
            output = enum_value("gov");
    }
    Row scheduler = world.attribute(region_object, "labor_scheduler_last_turn");
    if (scheduler != missing && !world.source.is_null(scheduler) && world.source.numeric(scheduler) >= 0) {
        auto chosen = enum_name(world, output);
        if (chosen != "food" && chosen != "wood" && chosen != "furniture") {
            Row parent_output = world.field(parent, "output");
            auto parent_name = enum_name(world, parent_output);
            output = (parent_name == "food" || parent_name == "wood" || parent_name == "furniture")
                ? parent_output : enum_value("food");
        }
    }
    world.set_attribute(child, "output", output);
    world.set_attribute(child, "last_career_switch", world.source.add_integer(int64_t(turn)));

    stage = 5;
    double cash = 0;
    double deposit = banks.deposit_balance(bank_index, parent);
    double liquid = funds.cash(funds.bind(parent)) + deposit;
    if (wealth_value > cost_of_living * 4) {
        int64_t floor = truth(world, parent, "is_trader")
            ? int64_t(cost_of_living * 10) + int64_t(number(world, region_object, "food_price", 1) * 45)
            : int64_t(cost_of_living * 2);
        double surplus = std::max(0.0, liquid - floor);
        double trust_target = std::min(int64_t(cost_of_living * 5),
                                       int64_t(cost_of_living * 3 + wealth_value * .02));
        cash = std::min(trust_target, surplus);
    } else {
        cash = std::min(funds.cash(funds.bind(parent)),
                        double(std::max<int64_t>(int64_t(std::pow(wealth_value, .72)), 1)));
    }
    if (cash > funds.cash(funds.bind(parent))) {
        double need = cash - funds.cash(funds.bind(parent));
        banks.withdraw(world, bank_index, parent, std::min(need, deposit), {region, turn, "birth_endowment_funding"});
    }
    funds.change(funds.bind(parent), -cash);
    Row inventory = world.attribute(child, "inventory");
    Row inventory_items = list_items(world, inventory);
    for (uint32_t i = 0; i < world.source.nodes[inventory_items].count; ++i)
        world.source.edges[world.source.nodes[inventory_items].start + i] = world.source.add_integer(0);
    world.source.edges[world.source.nodes[inventory_items].start + food] = world.source.add_integer(int64_t(food_given));
    bool cash_floating = world.actors.cash_floating[parent_row] || std::floor(cash) != cash;
    world.set_attribute(child, "cash", cash_floating ? world.source.add_number(cash)
                                                       : world.source.add_integer(int64_t(cash)));
    // initialize_agent deliberately leaves these unset for native children;
    // their livelihood starts when the career lifecycle later assigns one.
    if (wealth_value > cost_of_living * 4) {
        world.set_attribute(child, "_birth_parent_wealth", world.source.add_number(wealth_value));
        world.set_attribute(child, "_birth_protection_until",
                            world.source.add_integer(int64_t(turn + std::max(25.0, std::min(100.0, std::floor(cash))))));
    }
    inherit_customary_access(world, region_object, parent, child);
    Row cached = world.attribute(parent, "_cached_wealth");
    if (cached != missing) world.set_attribute(parent, "_cached_wealth", world.source.add_null());
    if (id_counter != missing) world.source.set_integer(id_counter, int64_t(next_id));
    wealth.cached[parent_row] = std::numeric_limits<double>::quiet_NaN();
    (void)region_name;
    return child_ref;
    } catch (const std::exception& error) {
        throw std::runtime_error("stage " + std::to_string(stage) + ": " + error.what());
    }
}

Row Reproduction::attempt(Row region, Row parent, Row parent_row, uint64_t turn,
                          double cost_of_living, size_t next_agents_count, CoreHistories& histories) {
    if (world.has_actor_role(parent_row, NativeChildRole)
            && double(turn) - world.actors.birth_round[parent_row] < 18) return missing;
    double reserve = nutrition.reserve(parent_row);
    double reserve_ratio = std::clamp(reserve / 40000.0, 0.0, 1.0);
    double deficit_fraction = nutrition.deficit_fraction(parent_row);
    double probability = .14 * std::exp(-2.0 * deficit_fraction) * (.4 + .6 * reserve_ratio);
    Row region_object = world.regions.objects.at(region);
    Row institutions = world.field(region_object, "_institutions");
    Row government = world.field(institutions, "gov");
    Row citizen_government = world.government_for_actor(parent);
    if (citizen_government != missing) government = world.reference(citizen_government);
    if (!world.source.is_null(government))
        probability *= std::max(0.0, number(world, world.resolve(government), "fertility_multiplier", 1.0));
    double wealth_value = wealth.value(world, banks, parent_row);
    if (wealth_value > cost_of_living) {
        probability *= std::max(.25, 1.0 / (1.0 + (wealth_value / cost_of_living) * .3));
        if (truth(world, parent, "is_trader")) {
            Row descendants = list_field(world, parent, "descendants");
            uint64_t living_children = 0;
            if (descendants != missing) for (uint32_t i = 0; i < world.source.nodes[descendants].count; ++i)
                if (world.flag(world.source.child(descendants, i), "alive")) ++living_children;
            double desired = 2.0 + 6.0 * std::exp(-wealth_value / std::max(1.0, cost_of_living * 3.0));
            probability *= std::exp(-std::max(0.0, double(living_children) - desired) / 2.0);
        }
    }
    bool eligible = number(world, parent, "last_reproduction") + 7 < double(turn);
    double draw = eligible ? cache.uniform() : 1.0;
    double parent_food = nutrition.food_units(world, parent_row);
    if (!eligible || draw >= probability || parent_food < 2) return missing;
    double max_agents = world.regions.max_agents[region];
    if (max_agents > 0 && world.regions.actor_offsets[region + 1] - world.regions.actor_offsets[region]
            + next_agents_count >= size_t(max_agents)) return missing;
    bool sewer = false;
    Row buildings = list_field(world, region_object, "buildings");
    if (buildings != missing) for (uint32_t i = 0; i < world.source.nodes[buildings].count; ++i)
        if (world.source.string(world.source.field(world.resolve(world.source.child(buildings, i)), "name")) == "trunk_sewer")
            sewer = true;
    double water_pollution = world.regions.pollution_water[region];
    if (!sewer && water_pollution > 20) {
        double survival = std::max(.35, 1.0 - (water_pollution - 20) * .008);
        if (cache.uniform() > survival) {
            histories.record_infant_fatality(world, region);
            world.set_attribute(parent, "last_reproduction", world.source.add_integer(int64_t(turn)));
            double loss = std::min(1.0, parent_food);
            nutrition.consume_food(world, parent_row, loss);
            CropProduction::record_actor_food_loss(world, region, turn, parent_row, loss,
                                                   "birth_food_cost", "failed_birth_provisions");
            return missing;
        }
    }
    world.set_attribute(parent, "last_reproduction", world.source.add_integer(int64_t(turn)));
    try {
        Row newborn = create_child(region, parent, parent_row, turn, cost_of_living, std::abs(wealth_value));
        if (world.birth_benefits_enabled) {
            Row institutions = world.field(world.regions.objects[region], "_institutions");
            Row government = world.field(institutions, "gov");
            Row citizen_government = world.government_for_actor(parent);
            if (citizen_government != missing) government = world.reference(citizen_government);
            if (!world.source.is_null(government)) {
                government = world.resolve(government);
                Row government_agent_ref = world.field(government, "agent");
                Row government_agent = world.resolve(government_agent_ref);
                if (truth(world, government, "baby_bonus_enabled")) {
                    const double bonus = std::max(0.0, number(world, government, "baby_bonus_amount"));
                    Row government_account = funds.bind(government_agent);
                    if (bonus > 0 && funds.cash(government_account) >= bonus) {
                        funds.change(government_account, -bonus);
                        funds.change(funds.bind(parent), bonus);
                        Row detail = economic_event_detail(world, {
                            {"newborn_id", world.source.add_integer(
                                world.source.integer(world.field(newborn, "id")))},
                            {"government", world.field(government, "name")}});
                        const uint64_t government_id = uint64_t(
                            world.source.integer(world.field(government_agent, "id")));
                        record_cash_transfer_event(world, region_object, "baby_bonus", turn,
                            government_id, world.actors.ids[parent_row], bonus, detail);
                    }
                }
                if (truth(world, government, "parental_leave_enabled")) {
                    const double duration = number(world, government, "parental_leave_duration");
                    if (duration > 0)
                        world.set_attribute(parent, "_parental_leave_turns_remaining",
                                            world.source.add_integer(int64_t(duration)));
                }
            }
        }
        return newborn;
    } catch (const std::exception& error) {
        throw std::runtime_error("child creation: " + std::string(error.what()));
    }
}

size_t Reproduction::spawn_immigrants(Row region, uint64_t turn, ActorOrder& order, RecordWriter& evidence) {
    Row region_object = world.regions.objects.at(region);
    Row institutions = world.field(region_object, "_institutions");
    Row government_ref = world.field(institutions, "gov");
    if (world.source.is_null(government_ref)) return 0;
    Row government = world.resolve(government_ref);
    if (!truth(world, government, "immigration_enabled")) return 0;
    Row last_value = world.attribute(government, "_last_immigration_turn");
    Row interval_value = world.attribute(government, "immigration_interval");
    Row count_value = world.attribute(government, "immigration_per_interval");
    const uint64_t last = last_value == missing || world.source.is_null(last_value)
        ? 0 : uint64_t(world.source.integer(last_value));
    const uint64_t interval = interval_value == missing || world.source.is_null(interval_value)
        ? 50 : uint64_t(world.source.integer(interval_value));
    const uint64_t immigrant_count = count_value == missing || world.source.is_null(count_value)
        ? 5 : uint64_t(world.source.integer(count_value));
    if (turn < last || turn - last < interval) return 0;
    world.set_attribute(government, "_last_immigration_turn", world.source.add_integer(int64_t(turn)));

    double food_scale = 1.0;
    {
        Row food_rec = world.region_recipe(region, world.commodity_id("food"));
        if (food_rec != missing) {
            Row pnode = world.dictionary_find(food_rec, "price");
            if (pnode != missing && !world.source.is_null(pnode)) {
                double fp = world.source.numeric(pnode);
                if (fp > 0.0) food_scale = std::max(0.1, fp);
            }
        }
    }
    const double min_sponsor_cash = 40.0 * food_scale;
    std::vector<Row> eligible;
    const Row begin = world.regions.actor_offsets[region];
    const Row end = world.regions.actor_offsets[region + 1];
    for (Row position = begin; position < end; ++position) {
        Row actor = order.rows[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
                || world.has_actor_role(actor, GovernmentRole) || world.has_actor_role(actor, TraderRole)
                || funds.cash(funds.bind(world.actors.objects[actor])) <= min_sponsor_cash) continue;
        const double born = world.actors.birth_round[actor];
        const double elapsed = std::max(0.0, double(turn) - born);
        const double age = born < 0 ? double(turn) - born
            : (world.actors.founding_age_offset[actor] > 0
                ? world.actors.founding_age_offset[actor] : 22) + elapsed;
        if (age > 20) eligible.push_back(actor);
    }
    if (eligible.empty()) return 0;

    Row template_agent = world.dictionary(world.dictionary(world.graph_root(), "extra"), "native_agent_template");
    Row region_agents = list_field(world, region_object, "agents");
    Row citizens = world.attribute(government, "citizen_ids");
    Row citizen_items = citizens == missing || world.source.is_null(citizens)
        ? missing : list_items(world, citizens);
    size_t created = 0;
    for (uint64_t i = 0; i < immigrant_count; ++i) {
        const bool rng_audit = std::getenv("COC_RNG_AUDIT") != nullptr;
        const uint64_t before = rng_audit ? random.state_signature() : 0;
        const Row parent_row = eligible[random.below(eligible.size())];
        if (rng_audit) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\"immigration_choice_audit\",\"eligible\":[";
            for (size_t j = 0; j < eligible.size(); ++j) {
                if (j) evidence << ',';
                evidence << world.actors.ids[eligible[j]];
            }
            evidence << "],\"parent_id\":" << world.actors.ids[parent_row]
                     << ",\"state_before\":\"" << before
                     << "\",\"state_after\":\"" << random.state_signature() << "\"}\n";
        }
        Row parent = world.actors.objects[parent_row];
        Row immigrant = world.resolve(world.clone_instance(template_agent));
        const uint64_t id = next_id++;
        const double cash_before = funds.cash(funds.bind(parent));
        const double share = std::max(0.0, std::min({cash_before * .3, 50.0 * food_scale, cash_before - 10.0 * food_scale}));
        world.set_attribute(immigrant, "id", world.source.add_integer(int64_t(id)));
        world.set_attribute(immigrant, "birth_round", world.source.add_integer(int64_t(turn)));
        world.set_attribute(immigrant, "founding_age_offset",
                            world.source.add_integer(int64_t(22 + ((id * 11) % 24))));
        world.set_attribute(immigrant, "is_native_child", world.source.add_boolean(false));
        world.set_attribute(immigrant, "parent", world.reference(parent));
        const Row output_id = world.actors.outputs[parent_row];
        world.set_attribute(immigrant, "output", output_id == missing
            ? world.source.add_null() : world.commodity_value(output_id));
        const std::string_view livelihood = world.actor_output_name(parent_row);
        world.set_attribute(immigrant, "primary_livelihood",
            output_id == missing || livelihood == "none" || livelihood == "gov"
                ? world.source.add_null() : world.commodity_value(output_id));
        world.set_attribute(immigrant, "livelihood_started_turn", world.source.add_integer(int64_t(turn)));
        for (auto field : {"origin_nation", "home_currency"}) {
            Row value = world.attribute(parent, field);
            world.set_attribute(immigrant, field,
                value == missing || world.source.is_null(value) ? world.source.add_null()
                                                                  : world.source.add_text(world.source.string(value)));
        }
        Row bank_ref = world.attribute(parent, "_bank_ref");
        if (bank_ref == missing || world.source.is_null(bank_ref)) {
            Row bank = world.regions.banks[region];
            bank_ref = bank == missing ? world.source.add_null() : world.reference(world.bank_objects[bank]);
        }
        world.set_attribute(immigrant, "_bank_ref", bank_ref);
        Row region_name = world.attribute(region_object, "name");
        world.set_attribute(immigrant, "region", region_name == missing ? world.source.add_null()
            : world.source.add_text(world.source.string(region_name)));
        seed_traits(immigrant, parent);
        Row descendants = world.attribute(parent, "descendants");
        if (descendants == missing || world.source.is_null(descendants)) {
            descendants = world.new_list({});
            world.set_attribute(parent, "descendants", descendants);
        }
        world.source.append_child(list_items(world, descendants), world.reference(immigrant));

        Row inventory = world.attribute(immigrant, "inventory");
        Row items = list_items(world, inventory);
        for (uint32_t good = 0; good < world.source.nodes[items].count; ++good)
            world.source.edges[world.source.nodes[items].start + good] = world.source.add_integer(0);
        const double parent_food = nutrition.food_units(world, parent_row);
        const double grant = std::max(0.0, std::min(4.0, std::floor(parent_food / 2.0)));
        if (grant > 0) nutrition.consume_food(world, parent_row, grant);
        world.source.edges[world.source.nodes[items].start + food] = world.source.add_number(grant);
        funds.change(funds.bind(parent), -share);
        world.set_attribute(immigrant, "cash", world.source.add_number(share));
        if (citizen_items != missing) world.source.append_child(citizen_items, world.source.add_integer(int64_t(id)));
        world.source.append_child(region_agents, world.reference(immigrant));
        const Row immigrant_ref = world.reference(immigrant);
        // Chain immigrants are appended to region.agents by Python before its
        // same-turn shuffle; they are not inserted beside their sponsor like
        // newborns are.
        order.record_appended(world, region, immigrant_ref);
        world.actors.actor_state_dirty[parent_row] |= 1;
        if (id_counter != missing) world.source.set_integer(id_counter, int64_t(next_id));
        evidence << "{\"turn\":" << turn << ",\"kind\":\"chain_immigration\",\"actor_id\":"
                 << id << ",\"parent_id\":" << world.actors.ids[parent_row]
                 << ",\"cash\":" << share << ",\"food\":" << grant << "}\n";
        ++created;
    }
    return created;
}
}
