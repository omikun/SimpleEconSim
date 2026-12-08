#include "world.hpp"
#include "gameplay_schema.hpp"
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace coc {
namespace {
void require(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}
}
World::World(Snapshot snapshot) : source(std::move(snapshot)) {
    Row version = source.field(source.root, "gameplay_flags_version");
    if (source.integer(version) >= 3 && source.integer(version) < gameplay_version) {
        Row flags = source.field(source.root, "flags");
        if (source.find(flags, "birth_benefits") == missing) {
            // Before the gate existed, policy-controlled birth benefits ran
            // whenever enabled by government, so preserve that saved behavior.
            source.put(flags, "birth_benefits", source.add_boolean(true));
            migrated_birth_benefit_flag = true;
        }
        if (source.find(flags, "chain_immigration") == missing)
            source.put(flags, "chain_immigration", source.add_boolean(false));
        source.set_integer(version, gameplay_version);
    }
    validate();
    index();
}
Row World::wallet_currency_row(std::string_view currency) {
    auto found = actors.wallet_currency_rows.find(std::string(currency));
    if (found != actors.wallet_currency_rows.end()) return found->second;
    const Row row = actors.wallet_currencies.size();
    actors.wallet_currencies.emplace_back(currency);
    actors.wallet_currency_rows.emplace(actors.wallet_currencies.back(), row);
    actors.ensure_wallet_capacity(actors.ids.size(), actors.wallet_currencies.size());
    return row;
}
Row World::resolve(Row row) const {
    if (source.nodes.at(row).tag != 'o') return row;
    if (source.nodes[row].count == 2 && source.string(source.child(row, 0)) == "ref") {
        auto object = source.integer(source.child(row, 1));
        require(object < objects.size(), "Dangling object reference");
        return objects[object];
    }
    return row;
}
Row World::field(Row object, std::string_view name) const {
    return source.field(source.field(resolve(object), "fields"), name);
}
Row World::dictionary(Row object, std::string_view key) const {
    Row entries = source.field(resolve(object), "items");
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row entry = source.child(entries, i);
        Row name = source.child(entry, 0);
        if (source.nodes[name].tag == 's' && source.string(name) == key)
            return source.child(entry, 1);
    }
    throw std::runtime_error("Missing graph dictionary key: " + std::string(key));
}
namespace {
struct NativeProfileSpec {
    std::string_view name;
    GameplayFlags flags;
};

using GF = GameplayFlag;
inline constexpr std::array native_profiles{
    NativeProfileSpec{"core", make_gameplay_flags()},
    NativeProfileSpec{"isolate:local_market", make_gameplay_flags(GF::local_market)},
    NativeProfileSpec{"market_trade", make_gameplay_flags(GF::local_market, GF::regional_trade, GF::forex)},
    NativeProfileSpec{"isolate:production", make_gameplay_flags(GF::production)},
    NativeProfileSpec{"isolate:household_lifecycle", make_gameplay_flags(GF::household_lifecycle)},
    NativeProfileSpec{"isolate:taxation", make_gameplay_flags(GF::taxation)},
    NativeProfileSpec{"isolate:food_spoilage", make_gameplay_flags(GF::food_spoilage)},
    NativeProfileSpec{"isolate:foraging", make_gameplay_flags(GF::foraging)},
    NativeProfileSpec{"isolate:disease", make_gameplay_flags(GF::disease)},
    NativeProfileSpec{"production_population", make_gameplay_flags(GF::production, GF::household_lifecycle)},
    NativeProfileSpec{"population_health", make_gameplay_flags(GF::household_lifecycle, GF::disease)},
    NativeProfileSpec{"population_health_trade",
                      make_gameplay_flags(GF::household_lifecycle, GF::disease, GF::regional_trade,
                                          GF::trade_epidemic_spread)},
    NativeProfileSpec{"population_benefits", make_gameplay_flags(GF::household_lifecycle, GF::birth_benefits)},
    NativeProfileSpec{"population_immigration",
                      make_gameplay_flags(GF::household_lifecycle, GF::chain_immigration)},
    NativeProfileSpec{"population_migration_immigration",
                      make_gameplay_flags(GF::household_lifecycle, GF::chain_immigration, GF::migration)},
    NativeProfileSpec{"population_wilderness_migration",
                      make_gameplay_flags(GF::household_lifecycle, GF::migration, GF::wilderness,
                                          GF::foraging, GF::household_food)},
    NativeProfileSpec{"population_growth",
                      make_gameplay_flags(GF::household_lifecycle, GF::chain_immigration, GF::birth_benefits,
                                          GF::frontier_claims)},
    NativeProfileSpec{"isolate:wilderness",
                      make_gameplay_flags(GF::wilderness, GF::foraging, GF::household_food,
                                          GF::household_lifecycle)},
    NativeProfileSpec{"isolate:chain_immigration", make_gameplay_flags(GF::chain_immigration)},
    NativeProfileSpec{"isolate:migration", make_gameplay_flags(GF::migration)},
    NativeProfileSpec{"isolate:frontier_claims", make_gameplay_flags(GF::frontier_claims)},
    NativeProfileSpec{"native_preview",
                      make_gameplay_flags(GF::production, GF::household_lifecycle, GF::local_market,
                                          GF::regional_trade, GF::forex)},
    NativeProfileSpec{"native_all",
                      make_gameplay_flags(GF::local_market, GF::regional_trade, GF::forex, GF::production,
                                          GF::household_lifecycle, GF::disease, GF::trade_epidemic_spread,
                                          GF::birth_benefits, GF::chain_immigration, GF::migration,
                                          GF::frontier_claims, GF::household_food, GF::wilderness,
                                          GF::taxation, GF::food_spoilage, GF::foraging)},
};

const NativeProfileSpec* find_native_profile(std::string_view name) {
    for (const auto& spec : native_profiles)
        if (spec.name == name) return &spec;
    return nullptr;
}
} // namespace

void World::validate() {
    require(source.integer(source.field(source.root, "schema_version")) == 1, "Unsupported world schema");
    require(source.integer(source.field(source.root, "gameplay_flags_version")) == gameplay_version,
            "Unsupported gameplay flags version");
    auto profile = source.string(source.field(source.root, "profile"));
    const NativeProfileSpec* spec = find_native_profile(profile);
    require(spec != nullptr, "Unsupported native gameplay profile");
    turn = source.integer(source.field(source.root, "turn"));
    Row flags = source.field(source.root, "flags");
    require(source.nodes[flags].count == gameplay_names.size() * 2, "Gameplay flag count mismatch");
    std::unordered_set<std::string_view> names;
    for (uint32_t i = 0; i < source.nodes[flags].count; i += 2)
        require(names.insert(source.string(source.child(flags, i))).second, "Duplicate gameplay flag");
    GameplayFlags actual;
    for (size_t i = 0; i < gameplay_names.size(); ++i) {
        char tag = source.nodes[source.field(flags, gameplay_names[i])].tag;
        require(tag == 't' || tag == 'f', "Invalid gameplay flag value");
        if (tag == 't') actual.set(static_cast<GameplayFlag>(i));
    }
    GameplayFlags expected = spec->flags;
    if (migrated_birth_benefit_flag) expected.set(GameplayFlag::birth_benefits);
    require(actual == expected, "Gameplay flags do not match native profile");
    gameplay_flags = spec->flags;
    local_market_enabled = has_flag(GameplayFlag::local_market);
    regional_trade_enabled = has_flag(GameplayFlag::regional_trade);
    forex_enabled = has_flag(GameplayFlag::forex);
    production_enabled = has_flag(GameplayFlag::production);
    household_lifecycle_enabled = has_flag(GameplayFlag::household_lifecycle);
    disease_enabled = has_flag(GameplayFlag::disease);
    trade_epidemic_spread_enabled = has_flag(GameplayFlag::trade_epidemic_spread);
    birth_benefits_enabled = has_flag(GameplayFlag::birth_benefits);
    chain_immigration_enabled = has_flag(GameplayFlag::chain_immigration);
    migration_enabled = has_flag(GameplayFlag::migration);
    frontier_claims_enabled = has_flag(GameplayFlag::frontier_claims);
    household_food_enabled = has_flag(GameplayFlag::household_food);
    wilderness_enabled = has_flag(GameplayFlag::wilderness);
    taxation_enabled = has_flag(GameplayFlag::taxation);
    food_spoilage_enabled = has_flag(GameplayFlag::food_spoilage);
    foraging_enabled = has_flag(GameplayFlag::foraging);
    Row graph = source.field(source.field(source.root, "state"), "graph");
    Row list = source.field(graph, "objects");
    require(source.nodes[list].tag == 'l', "Expected object table");
    objects.reserve(source.nodes[list].count);
    for (uint32_t i = 0; i < source.nodes[list].count; ++i) {
        Row object = source.child(list, i);
        require(source.integer(source.field(object, "id")) == i, "Invalid object table identity");
        auto type = source.string(source.field(object, "type"));
        if (type == "agent.Agent") {
            Row id = source.field(source.field(object, "fields"), "id");
            actor_objects_by_id.emplace(source.integer(id), object);
        }
        objects.push_back(object);
    }
    // References can be forward or cyclic. Validate only after the table exists.
    for (Row row = 0; row < source.nodes.size(); ++row) {
        const auto& node = source.nodes[row];
        if (node.tag == 'o') {
            std::unordered_set<std::string_view> keys;
            for (uint32_t i = 0; i < node.count; i += 2)
                require(keys.insert(source.string(source.child(row, i))).second, "Duplicate object key");
        }
        resolve(row);
    }
    for (Row object : objects) {
        if (source.string(source.field(object, "type")) != "government.Government") continue;
        Row citizens = attribute(object, "citizen_ids");
        if (citizens == missing || source.is_null(citizens)) continue;
        Row items = source.find(resolve(citizens), "items");
        if (items == missing) continue;
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
            Row id = source.child(items, i);
            if (source.nodes[id].tag == 'i') government_by_citizen.try_emplace(source.integer(id), object);
        }
    }
    Row root = source.field(graph, "root");
    dictionary(root, "python_rng");
    dictionary(root, "numpy_rng");
}
Row World::append_actor_columns(Row region, Row person) {
    person = resolve(person);
    if (region >= regions.objects.size()) throw std::out_of_range("Invalid region row for actor");
    const auto id = source.integer(field(person, "id"));
    auto known_id = actor_objects_by_id.find(id);
    if (known_id != actor_objects_by_id.end() && known_id->second != person)
        throw std::runtime_error("Duplicate actor ID");
    const Row actor = actors.ids.size();
    actors.ids.push_back(id);
    actors.objects.push_back(person);
    actors.regions.push_back(region);
    Row parent = field(person, "parent");
    Row parent_object = parent == missing || source.is_null(parent) ? missing : resolve(parent);
    actors.parent_objects.push_back(parent_object);
    Row grandparent = parent_object == missing ? missing : field(parent_object, "parent");
    actors.grandparent_objects.push_back(grandparent == missing || source.is_null(grandparent)
        ? missing : resolve(grandparent));
    actors.parent_slots.push_back(missing);
    const Row destination = attribute(person, "destination_region");
    actors.destination_regions.push_back(destination == missing || source.is_null(destination)
        ? missing : region_row(resolve(destination)));
    actors.destination_region_dirty.push_back(0);
    const Row trade_good = attribute(person, "trade_good");
    const bool has_trade_good = trade_good != missing && !source.is_null(trade_good);
    Row trade_good_name = missing;
    if (has_trade_good) {
        if (source.nodes[trade_good].tag == 's') trade_good_name = trade_good;
        else if (source.nodes[trade_good].tag == 'o') trade_good_name = source.field(resolve(trade_good), "name");
    }
    actors.trade_good_ids.push_back(has_trade_good && trade_good_name != missing
        ? commodity_id(source.string(trade_good_name)) : missing);
    actors.trade_good_values.push_back(trade_good);
    actors.trade_good_present.push_back(has_trade_good);
    actors.trade_good_dirty.push_back(0);
    Row output = field(person, "output");
    Row output_id = missing;
    if (!source.is_null(output)) {
        output_id = commodity_id(source.string(source.field(output, "name")));
        if (output_id != missing && commodity_values[output_id] == missing)
            commodity_values[output_id] = output;
    }
    actors.outputs.push_back(output_id);
    actors.employee_order.push_back(UINT64_MAX);
    actors.employee_index_dirty = true;
    actor_rows_by_object.resize(source.nodes.size(), missing);
    actor_objects_by_id[id] = person;
    actors.parked_cargo.emplace_back();
    actors.cash.push_back(source.numeric(field(person, "cash")));
    const Row cash = field(person, "cash");
    actors.cash_floating.push_back(source.nodes[cash].tag == 'd');
    const Row consumption_multiplier = field(person, "consumption_multiplier");
    actors.consumption_multiplier.push_back(source.numeric(consumption_multiplier));
    actors.consumption_multiplier_cells.push_back(consumption_multiplier);
    actors.consumption_multiplier_dirty.push_back(0);
    const Row calorie_need = field(person, "calorie_need_kcal");
    actors.calorie_need_kcal.push_back(source.numeric(calorie_need));
    actors.calorie_need_cells.push_back(calorie_need);
    actors.calorie_need_dirty.push_back(0);
    const Row fatigue = attribute(person, "work_fatigue");
    actors.work_fatigue.push_back(fatigue == missing || source.is_null(fatigue) ? 0 : source.numeric(fatigue));
    actors.work_fatigue_cells.push_back(fatigue);
    actors.work_fatigue_dirty.push_back(0);
    actors.birth_round.push_back(source.numeric(field(person, "birth_round")));
    const Row founding_age = attribute(person, "founding_age_offset");
    actors.founding_age_offset.push_back(founding_age == missing || source.is_null(founding_age)
        ? 0 : source.numeric(founding_age));
    const Row origin_nation = attribute(person, "origin_nation");
    Row origin_nation_row = missing;
    if (origin_nation != missing && !source.is_null(origin_nation)) {
        const auto origin_name = source.string(origin_nation);
        for (Row nation = 0; nation < nations.names.size(); ++nation)
            if (nations.names[nation] == origin_name) { origin_nation_row = nation; break; }
    }
    actors.origin_nation_rows.push_back(origin_nation_row);
    actors.homesteader.push_back(flag(person, "is_homesteader"));
    const Row military_xp = attribute(person, "military_xp");
    actors.military_xp.push_back(military_xp == missing || source.is_null(military_xp)
        ? .2 : source.numeric(military_xp));
    const Row wage = attribute(person, "wage");
    const bool has_wage = wage != missing && !source.is_null(wage);
    actors.wage.push_back(has_wage ? source.numeric(wage) : 0);
    actors.wage_present.push_back(has_wage);
    const Row shift = attribute(person, "shift_hours");
    actors.shift_hours.push_back(shift == missing || source.is_null(shift) ? 8 : source.numeric(shift));
    actors.company_store_enabled.push_back(flag(person, "company_store_enabled"));
    const Row pay_mode = attribute(person, "pay_mode");
    uint8_t pay = PayModeMissing;
    if (pay_mode != missing) {
        if (source.is_null(pay_mode)) pay = PayModeNull;
        else {
            const auto name = source.string(pay_mode);
            pay = name == "cash" ? PayModeCash : name == "scrip" ? PayModeScrip : PayModeOther;
        }
    }
    actors.pay_mode.push_back(pay);
    const Row health = attribute(person, "health_attrition");
    actors.health_attrition.push_back(health == missing || source.is_null(health) ? 0 : source.numeric(health));
    const Row engineering = attribute(person, "engineering_work_share");
    actors.engineering_work_share.push_back(engineering == missing || source.is_null(engineering)
        ? 0 : source.numeric(engineering));
    const Row travel = attribute(person, "subsistence_travel_work");
    actors.subsistence_travel_work.push_back(travel == missing || source.is_null(travel) ? .5 : source.numeric(travel));
    const Row engineering_turn = attribute(person, "engineering_work_turn");
    actors.engineering_work_turn.push_back(engineering_turn == missing || source.is_null(engineering_turn)
        ? UINT64_MAX : source.integer(engineering_turn));
    const Row arrival_turn = attribute(person, "subsistence_arrival_turn");
    actors.subsistence_arrival_turn.push_back(arrival_turn == missing || source.is_null(arrival_turn)
        ? UINT64_MAX : source.integer(arrival_turn));
    const Row remaining_cash = attribute(person, "remainingCash");
    const bool has_remaining_cash = remaining_cash != missing && !source.is_null(remaining_cash);
    actors.remaining_cash.push_back(has_remaining_cash ? source.numeric(remaining_cash) : 0);
    actors.remaining_cash_cells.push_back(remaining_cash);
    actors.remaining_cash_present.push_back(has_remaining_cash);
    actors.remaining_cash_dirty.push_back(0);
    const Row hungry_steps = attribute(person, "hungry_steps");
    require(hungry_steps != missing, "Missing nutrition field");
    actors.hungry_steps.push_back(source.numeric(hungry_steps));
    actors.hungry_steps_cells.push_back(hungry_steps);
    actors.hungry_steps_dirty.push_back(0);
    const Row retained = attribute(person, "retained_earnings");
    actors.retained_earnings.push_back(retained == missing || source.is_null(retained)
        ? 0 : source.numeric(retained));
    actors.retained_earnings_dirty.push_back(0);
    const Row food_purchased = attribute(person, "food_purchased");
    actors.food_purchased.push_back(food_purchased == missing || source.is_null(food_purchased)
        ? 0 : source.numeric(food_purchased));
    actors.food_purchased_dirty.push_back(0);
    const Row food_levied = attribute(person, "food_levied_this_turn");
    actors.food_levied_this_turn.push_back(food_levied == missing || source.is_null(food_levied)
        ? 0 : source.numeric(food_levied));
    actors.food_levied_cells.push_back(food_levied);
    actors.food_levied_floating.push_back(food_levied != missing && source.nodes[food_levied].tag == 'd');
    const Row food_cap = attribute(person, "food_levy_cap_this_turn");
    const bool has_food_cap = food_cap != missing && !source.is_null(food_cap);
    actors.food_levy_cap_this_turn.push_back(has_food_cap ? source.numeric(food_cap) : 0);
    actors.food_levy_cap_cells.push_back(food_cap);
    actors.food_levy_cap_present.push_back(has_food_cap);
    const Row food_aid = attribute(person, "food_aid_received_this_turn");
    actors.food_aid_received_this_turn.push_back(food_aid == missing || source.is_null(food_aid)
        ? 0 : source.numeric(food_aid));
    actors.food_aid_received_cells.push_back(food_aid);
    actors.food_aid_received_floating.push_back(food_aid != missing && source.nodes[food_aid].tag == 'd');
    actors.food_turn_state_dirty.push_back(0);
    const Row emergency_food = attribute(person, "emergency_food_units");
    actors.emergency_food_units.push_back(emergency_food == missing || source.is_null(emergency_food)
        ? 0 : source.numeric(emergency_food));
    const Row social_class = attribute(person, "social_class");
    Row social_name = social_class;
    if (social_class != missing && !source.is_null(social_class) && source.nodes[social_class].tag == 'o')
        social_name = source.find(social_class, "name");
    uint8_t social_id = UnsetSocialClass;
    if (social_name != missing && !source.is_null(social_name) && source.nodes[social_name].tag == 's') {
        const auto name = source.string(social_name);
        if (name == "constable") social_id = ConstableClass;
        else {
            for (uint8_t i = 0; i < actor_social_class_names.size(); ++i)
                if (name == actor_social_class_names[i]) { social_id = i; break; }
            if (social_id == UnsetSocialClass) social_id = OtherSocialClass;
        }
    }
    actors.social_classes.push_back(social_id);
    actors.social_class_dirty.push_back(0);
    const Row alive = field(person, "alive");
    require(source.nodes[alive].tag == 't' || source.nodes[alive].tag == 'f', "Invalid alive flag");
    actors.alive.push_back(source.nodes[alive].tag == 't');
    actors.military.push_back(flag(person, "military_unit_id"));
    const Row company = attribute(person, "company_owned");
    actors.company_owned.push_back(company != missing && !source.is_null(company));
    actors.company_owner_slots.push_back(missing);
    const Row livelihood = field(person, "primary_livelihood");
    actors.has_primary_livelihood.push_back(livelihood != missing && !source.is_null(livelihood));
    actors.primary_livelihood_dirty.push_back(0);
    actors.business_closed.push_back(flag(person, "business_closed"));
    actors.in_workhouse.push_back(flag(person, "in_workhouse"));
    const auto& revolt_ids = regions.pollution_revolt_ids.at(region);
    actors.work_withheld.push_back(flag(person, "is_striking") || flag(person, "in_revolt")
        || revolt_ids.find(id) != revolt_ids.end());
    uint8_t roles = 0;
    if (flag(person, "is_corporation")) roles |= CorporationRole;
    if (flag(person, "is_government")) roles |= GovernmentRole;
    if (flag(person, "is_trader")) roles |= TraderRole;
    if (flag(person, "is_lord")) roles |= LordRole;
    if (flag(person, "is_native_child")) roles |= NativeChildRole;
    actors.role_flags.push_back(roles);
    actors.actor_state_dirty.push_back(0);
    actor_rows_by_object[person] = actor;
    actors.parent_slots[actor] = actor_row(parent_object);

    const Row stock = source.field(resolve(field(person, "inventory")), "items");
    const Row basis = source.field(resolve(field(person, "cost_basis")), "items");
    const Row exported = source.field(resolve(field(person, "inventory_export")), "items");
    const Row foreign = source.field(resolve(field(person, "inventory_foreign")), "items");
    const auto goods_count = source.nodes[stock].count;
    require(source.nodes[basis].count == goods_count && source.nodes[exported].count == goods_count &&
            source.nodes[foreign].count == goods_count, "Actor inventory column length mismatch");
    for (uint32_t good = 0; good < goods_count; ++good) {
        actors.inventory.push_back(source.numeric(source.child(stock, good)));
        actors.inventory_graph_values.push_back(source.numeric(source.child(stock, good)));
        actors.inventory_graph_floating.push_back(source.nodes[source.child(stock, good)].tag == 'd');
        actors.inventory_graph_dirty.push_back(0);
        actors.cost_basis.push_back(source.numeric(source.child(basis, good)));
        actors.cost_basis_graph_values.push_back(source.numeric(source.child(basis, good)));
        actors.cost_basis_graph_dirty.push_back(0);
        actors.inventory_export.push_back(source.numeric(source.child(exported, good)));
        actors.inventory_foreign.push_back(source.numeric(source.child(foreign, good)));
        actors.inventory_export_floating.push_back(source.nodes[source.child(exported, good)].tag == 'd');
        actors.inventory_foreign_floating.push_back(source.nodes[source.child(foreign, good)].tag == 'd');
        actors.inventory_export_dirty.push_back(0);
        actors.inventory_foreign_dirty.push_back(0);
        actors.inventory_transit.push_back(0);
    }
    actors.inventory_offsets.push_back(actors.inventory.size());
    actors.ensure_wallet_capacity(actors.ids.size(), actors.wallet_currencies.size());
    actors.wallet_order_counts.push_back(0);
    actors.wallet_dirty_counts.push_back(0);
    const Row wallets = attribute(person, "wallets");
    if (wallets != missing && !source.is_null(wallets)) {
        const Row entries = source.field(resolve(wallets), "items");
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            const Row pair = source.child(entries, i);
            const Row currency = source.child(pair, 0), value = source.child(pair, 1);
            const Row column = wallet_currency_row(source.string(currency));
            actors.wallet_balances[actors.wallet_cell(actors.ids.size() - 1, column)] = source.numeric(value);
            const size_t order_cell = actors.wallet_cell(actors.ids.size() - 1,
                                                         actors.wallet_order_counts.back()++);
            actors.wallet_order_columns[order_cell] = column;
        }
    }
    const Row parked = attribute(person, "parked_foreign");
    if (parked != missing && !source.is_null(parked)) {
        const Row entries = source.field(resolve(parked), "items");
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            const Row pair = source.child(entries, i);
            const auto location = region_rows_by_name.find(std::string(source.string(source.child(pair, 0))));
            if (location == region_rows_by_name.end()) continue;
            const Row stocks = source.field(resolve(source.child(pair, 1)), "items");
            Actors::ParkedCargo cargo;
            cargo.region = location->second;
            cargo.goods.reserve(source.nodes[stocks].count);
            for (uint32_t good = 0; good < source.nodes[stocks].count; ++good)
                cargo.goods.push_back(source.numeric(source.child(stocks, good)));
            actors.parked_cargo.back().push_back(std::move(cargo));
        }
    }
    const Row employer = field(person, "employer");
    actors.employers.push_back(employer == missing || source.is_null(employer) ? missing : actor_row(resolve(employer)));
    return actor;
}

void World::index() {
    Row graph = source.field(source.field(source.root, "state"), "graph");
    Row root = source.field(graph, "root");
    commodity_ids.clear();
    region_rows_by_name.clear();
    Row goods = source.field(source.root, "goods");
    commodity_ids.reserve(source.nodes[goods].count);
    commodity_names.clear();
    for (uint32_t i = 0; i < source.nodes[goods].count; ++i) {
        Row good = source.child(goods, i);
        const auto name = std::string(source.string(source.field(good, "name")));
        const Row id = source.integer(source.field(good, "value"));
        auto inserted = commodity_ids.emplace(name, id);
        require(inserted.second, "Duplicate commodity name");
        if (id >= commodity_names.size()) commodity_names.resize(id + 1);
        commodity_names[id] = std::move(name);
    }
    commodity_values.assign(commodity_names.size(), missing);
    regions.recipe_stride = commodity_names.size();
    Row tiles = resolve(dictionary(root, "tiles"));
    Row items = source.field(tiles, "items");
    std::unordered_map<Row, Row> bank_rows;
    actor_rows_by_object.assign(source.nodes.size(), missing);
    region_rows_by_object.assign(source.nodes.size(), missing);
    for (uint32_t region = 0; region < source.nodes[items].count; ++region) {
        Row tile = resolve(source.child(items, region));
        regions.objects.push_back(tile);
        const size_t recipe_begin = regions.recipe_rows.size();
        regions.recipe_rows.resize(recipe_begin + regions.recipe_stride, missing);
        regions.recipe_key_rows.resize(recipe_begin + regions.recipe_stride, missing);
        Row recipe_book = attribute(tile, "recipes");
        if (recipe_book != missing && !source.is_null(recipe_book)) {
            Row recipe_items = source.field(resolve(recipe_book), "items");
            for (uint32_t i = 0; i < source.nodes[recipe_items].count; ++i) {
                Row pair = source.child(recipe_items, i);
                Row key = source.child(pair, 0);
                Row name = source.nodes[key].tag == 's' ? key : source.field(resolve(key), "name");
                Row good = name == missing ? missing : commodity_id(source.string(name));
                if (good != missing && good < regions.recipe_stride) {
                    regions.recipe_rows[recipe_begin + good] = source.child(pair, 1);
                    regions.recipe_key_rows[recipe_begin + good] = key;
                }
            }
        }
        const Row home_currency = attribute(tile, "home_currency");
        regions.home_currency_rows.push_back(home_currency == missing || source.is_null(home_currency)
            ? missing : wallet_currency_row(source.string(home_currency)));
        regions.seasonal_work_orders.push_back(attribute(tile, "seasonal_work_orders"));
        regions.seasonal_work_order_records.emplace_back();
        const Row work_orders = regions.seasonal_work_orders.back();
        if (work_orders != missing && !source.is_null(work_orders)) {
            const Row entries = source.field(resolve(work_orders), "items");
            auto& records = regions.seasonal_work_order_records.back();
            records.reserve(source.nodes[entries].count);
            for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
                Regions::SeasonalWorkOrder record;
                record.object = source.child(entries, i);
                records.push_back(std::move(record));
            }
        }
        regions.pollution_revolt_ids.emplace_back();
        Row revolt_ids = attribute(tile, "pollution_revolt_ids");
        if (revolt_ids != missing && !source.is_null(revolt_ids)) {
            Row rebels = source.field(resolve(revolt_ids), "items");
            for (uint32_t i = 0; i < source.nodes[rebels].count; ++i)
                regions.pollution_revolt_ids.back().insert(source.integer(source.child(rebels, i)));
        }
        regions.names.emplace_back(source.string(field(tile, "name")));
        region_rows_by_object[tile] = region;
        region_rows_by_name.emplace(regions.names.back(), region);
        regions.wilderness.push_back(flag(tile, "wilderness"));
        regions.ocean.push_back(flag(tile, "is_ocean"));
        Row elevation = attribute(tile, "elevation");
        regions.elevation.push_back(elevation == missing || source.is_null(elevation)
            ? 0 : source.numeric(elevation));
        Row wilderness_population = attribute(tile, "wilderness_pop");
        regions.wilderness_population.push_back(wilderness_population == missing || source.is_null(wilderness_population)
            ? 0 : source.numeric(wilderness_population));
        Row workday = attribute(tile, "workday_cap");
        regions.workday_cap.push_back(workday == missing || source.is_null(workday) ? 8 : source.numeric(workday));
        Row soil = attribute(tile, "soil_fertility"), pollution = attribute(tile, "pollution_water");
        regions.soil_fertility.push_back(soil == missing || source.is_null(soil) ? 1 : source.numeric(soil));
        regions.pollution_water.push_back(pollution == missing || source.is_null(pollution) ? 0 : source.numeric(pollution));
        double food_terrain = 1;
        Row terrain = attribute(tile, "terrain");
        if (terrain != missing && !source.is_null(terrain)) {
            Row entries = source.field(resolve(terrain), "items");
            for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
                Row pair = source.child(entries, i), key = source.child(pair, 0);
                if (source.nodes[key].tag == 'o' && source.string(source.field(key, "name")) == "food")
                    food_terrain = source.numeric(source.child(pair, 1));
            }
        }
        regions.food_terrain.push_back(std::max(0.0, food_terrain));
        auto region_number = [&](std::string_view name, double fallback) {
            Row value = attribute(tile, name);
            return value == missing || source.is_null(value) ? fallback : source.numeric(value);
        };
        regions.crop_yield_per_area.push_back(region_number("crop_yield_per_area", 120));
        regions.scenario_food_yield_modifier.push_back(region_number("scenario_food_yield_modifier", 1));
        Row modifier_until = attribute(tile, "scenario_food_yield_modifier_until");
        regions.scenario_food_yield_modifier_until_present.push_back(modifier_until != missing
            && !source.is_null(modifier_until));
        regions.scenario_food_yield_modifier_until.push_back(regions.scenario_food_yield_modifier_until_present.back()
            ? source.integer(modifier_until) : 0);
        uint64_t input_turn = UINT64_MAX;
        double input_factor = 1;
        Row crop_inputs = attribute(tile, "crop_inputs");
        if (crop_inputs != missing && !source.is_null(crop_inputs)) {
            Row turn = dictionary_find(crop_inputs, "turn");
            if (turn != missing) {
                input_turn = source.integer(turn);
                Row factor = dictionary_find(crop_inputs, "factor");
                if (factor != missing) input_factor = source.numeric(factor);
            }
        }
        regions.crop_input_turn.push_back(input_turn);
        regions.crop_input_factor.push_back(input_factor);
        regions.agricultural_area.push_back(region_number("agricultural_area", 0));
        Row max_agents = attribute(tile, "max_agents");
        regions.max_agents_present.push_back(max_agents != missing && !source.is_null(max_agents));
        regions.max_agents.push_back(regions.max_agents_present.back() ? source.numeric(max_agents) : 0);
        Row phase_offset = attribute(tile, "seasonal_phase_offset");
        regions.seasonal_phase_offset.push_back(phase_offset == missing || source.is_null(phase_offset)
            ? 0 : source.integer(phase_offset));
        Row economy_version = attribute(tile, "food_economy_version");
        regions.food_economy_version_cells.push_back(economy_version);
        regions.food_economy_v2.push_back(economy_version != missing && !source.is_null(economy_version)
            && source.numeric(economy_version) == 2);
        regions.food_economy_version_dirty.push_back(0);
        Row opening_mode = attribute(tile, "food_opening_mode");
        regions.food_opening_balanced.push_back(opening_mode != missing && !source.is_null(opening_mode)
            && source.nodes[opening_mode].tag == 's' && source.string(opening_mode) == "balanced");
        auto opening_value = [&](std::string_view name) {
            Row cell = attribute(tile, name);
            return std::pair<Row, double>{cell, cell == missing || source.is_null(cell) ? 0 : source.numeric(cell)};
        };
        auto [cost_cell, cost] = opening_value("cost_of_living");
        auto [food_cell, food] = opening_value("food_price");
        auto [all_cell, all] = opening_value("all_goods_price");
        regions.cost_of_living_cells.push_back(cost_cell);
        regions.food_price_cells.push_back(food_cell);
        regions.all_goods_price_cells.push_back(all_cell);
        regions.cost_of_living.push_back(cost);
        regions.food_price.push_back(food);
        regions.all_goods_price.push_back(all);
        regions.opening_price_dirty.push_back(0);
        Row bank = field(field(tile, "_institutions"), "bank");
        if (source.is_null(bank)) {
            regions.banks.push_back(missing);
        } else {
            Row bank_object = resolve(bank);
            auto inserted = bank_rows.emplace(bank_object, bank_objects.size());
            if (inserted.second) bank_objects.push_back(bank_object);
            else ++shared_bank_regions;
            regions.banks.push_back(inserted.first->second);
        }
    }
    // Flatten tile adjacency once for population features that inspect frontier
    // neighborhoods; this avoids dictionary traversals in the turn loop.
    for (Row region = 0; region < regions.objects.size(); ++region) {
        Row neighbors = attribute(regions.objects[region], "neighbors");
        if (neighbors != missing && !source.is_null(neighbors)) {
            Row keys = source.field(resolve(neighbors), "insertion_keys");
            if (keys != missing) {
                for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
                    const auto name = source.string(source.child(keys, i));
                    Row neighbor = dictionary_find(neighbors, name);
                    auto found = region_rows_by_object.at(resolve(neighbor));
                    require(found != missing, "Neighbor tile is outside imported regions");
                    regions.neighbor_regions.push_back(found);
                }
            } else {
                Row entries = source.field(resolve(neighbors), "items");
                for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
                    Row neighbor = resolve(source.child(source.child(entries, i), 1));
                    auto found = region_rows_by_object.at(neighbor);
                    require(found != missing, "Neighbor tile is outside imported regions");
                    regions.neighbor_regions.push_back(found);
                }
            }
        }
        regions.neighbor_offsets.push_back(regions.neighbor_regions.size());
    }
    // Materialize turn traversal order at import. Runtime scheduling should
    // not need to walk the serialized nation/province/tile graph each turn.
    std::vector<uint8_t> scheduled(regions.objects.size());
    Row nations = source.field(resolve(dictionary(root, "nations")), "items");
    regions.nation_rows.assign(regions.objects.size(), missing);
    regions.province_rows.assign(regions.objects.size(), missing);
    for (uint32_t nation_index = 0; nation_index < source.nodes[nations].count; ++nation_index) {
        Row nation = resolve(source.child(nations, nation_index));
        const Row nation_row = this->nations.objects.size();
        this->nations.objects.push_back(nation);
        Row nation_name = field(nation, "name");
        Row nation_currency = field(nation, "currency");
        this->nations.names.emplace_back(nation_name == missing ? std::string_view{} : source.string(nation_name));
        this->nations.currencies.emplace_back(nation_currency == missing ? std::string_view{} : source.string(nation_currency));
        Row provinces = source.field(resolve(field(nation, "provinces")), "items");
        for (uint32_t province_index = 0; province_index < source.nodes[provinces].count; ++province_index) {
            Row province = resolve(source.child(provinces, province_index));
            const Row province_row = this->provinces.objects.size();
            this->provinces.objects.push_back(province);
            this->provinces.nation_rows.push_back(nation_row);
            Row province_name = field(province, "name");
            this->provinces.names.emplace_back(province_name == missing ? std::string_view{} : source.string(province_name));
            Row province_tiles = source.field(resolve(field(province, "tiles")), "items");
            regions.turn_group_is_provincial.push_back(1);
            for (uint32_t tile_index = 0; tile_index < source.nodes[province_tiles].count; ++tile_index) {
                Row tile = resolve(source.child(province_tiles, tile_index));
                Row region = region_rows_by_object.at(tile);
                require(!scheduled[region], "Region in multiple provinces");
                scheduled[region] = 1;
                regions.turn_group_regions.push_back(region);
                regions.nation_rows[region] = nation_row;
                regions.province_rows[region] = province_row;
                this->provinces.tile_regions.push_back(region);
            }
            regions.turn_group_offsets.push_back(regions.turn_group_regions.size());
            this->provinces.tile_offsets.push_back(this->provinces.tile_regions.size());
            this->nations.province_rows.push_back(province_row);
        }
        this->nations.province_offsets.push_back(this->nations.province_rows.size());
    }
    for (Row region = 0; region < regions.objects.size(); ++region) {
        if (scheduled[region]) continue;
        regions.turn_group_is_provincial.push_back(0);
        regions.turn_group_regions.push_back(region);
        regions.turn_group_offsets.push_back(regions.turn_group_regions.size());
    }
    for (uint32_t region = 0; region < regions.objects.size(); ++region) {
        Row tile = regions.objects[region];
        Row members = source.field(resolve(field(tile, "agents")), "items");
        for (uint32_t j = 0; j < source.nodes[members].count; ++j) {
            Row person = resolve(source.child(members, j));
            Row existing = actor_row(person);
            if (existing != missing) {
                auto id = source.integer(field(person, "id"));
                const Row previous_region = actors.regions.at(existing);
                throw std::runtime_error("Actor " + std::to_string(id) + " belongs to regions "
                    + std::to_string(previous_region) + " and " + std::to_string(region));
            }
            Row actor = append_actor_columns(region, person);
            regions.actor_roster.push_back(actor);
        }
        regions.actor_offsets.push_back(regions.actor_roster.size());
    }
    for (Row actor = 0; actor < actors.objects.size(); ++actor) {
        actors.parent_slots[actor] = actor_row(actors.parent_objects[actor]);
        Row employer = field(actors.objects[actor], "employer");
        if (employer == missing || source.is_null(employer)) actors.employers[actor] = missing;
        else {
            actors.employers[actor] = actor_row(resolve(employer));
            require(actors.employers[actor] != missing, "Employer outside world actor table");
        }
    }
    for (Row actor = 0; actor < actors.objects.size(); ++actor) {
        Row company = attribute(actors.objects[actor], "company_owned");
        if (company != missing && !source.is_null(company))
            actors.company_owner_slots[actor] = actor_row(resolve(company));
    }
    farms.region_rows.resize(regions.objects.size());
    farms.rows_by_object.assign(source.nodes.size(), missing);
    for (Row region = 0; region < regions.objects.size(); ++region) index_region_farms(region);
    rebuild_employee_index();
}
Row World::register_actor_runtime(Row region, Row actor) {
    if (region >= regions.objects.size()) throw std::out_of_range("Invalid region row for new actor");
    actor = resolve(actor);
    const Row existing = actor_row(actor);
    if (existing != missing) {
        if (actors.regions.at(existing) != region)
            throw std::runtime_error("Actor roster moved an actor to a different region");
        return existing;
    }
    return append_actor_columns(region, actor);
}
void World::finalize_actor_appends(const std::vector<Row>& appended) {
    for (Row actor : appended) {
        const Row employer = field(actors.objects.at(actor), "employer");
        actors.employers[actor] = employer == missing || source.is_null(employer)
            ? missing : actor_row(resolve(employer));
        const Row company = attribute(actors.objects.at(actor), "company_owned");
        actors.company_owner_slots[actor] = company == missing || source.is_null(company)
            ? missing : actor_row(resolve(company));
        if (has_actor_role(actor, CorporationRole)) {
            const Row owner = attribute(actors.objects.at(actor), "owner");
            if (owner != missing && !source.is_null(owner)) {
                const Row owner_row = actor_row(resolve(owner));
                if (owner_row != missing) {
                    actors.company_owner_slots[owner_row] = actor;
                    actors.company_owned[owner_row] = 1;
                }
            }
            // Re-bind any existing workers whose _pending_employer points to this newly appended corp (e.g. spin-offs)
            const Row corp_obj = actors.objects.at(actor);
            const Row r = actors.regions.at(actor);
            for (Row pos = regions.actor_offsets[r]; pos < regions.actor_offsets[r + 1]; ++pos) {
                const Row w = regions.actor_roster[pos];
                if (w == actor || !actors.alive[w]) continue;
                const Row pemp = attribute(actors.objects[w], "_pending_employer");
                if (pemp != missing && !source.is_null(pemp) && resolve(pemp) == corp_obj) {
                    set_attribute(actors.objects[w], "employer", pemp);
                    set_attribute(actors.objects[w], "_pending_employer", source.add_null());
                }
            }
        }
        const uint64_t id = actors.ids[actor];
        for (Row farm = 0; farm < farms.objects.size(); ++farm) {
            if (farms.operator_ids[farm] == id) farms.operators[farm] = actor;
            if (farms.employer_present[farm] && !farms.employer_is_null[farm]
                    && farms.employer_ids[farm] == id) farms.employers[farm] = actor;
        }
    }
    if (!appended.empty()) rebuild_employee_index();
}
void World::rebuild_index() {
    actors = Actors{};
    regions = Regions{};
    farms = FarmRecords{};
    bank_objects.clear();
    shared_bank_regions = 0;
    index();
    actor_roster_dirty = false;
}
}
