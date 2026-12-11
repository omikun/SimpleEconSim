#include "institution_food.hpp"
#include "economic_ledger.hpp"
#include "meal_orders.hpp"
#include "python_floor_divide.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace coc {
namespace {
double optional(const World& world, Row object, std::string_view key, double fallback) {
    Row value = world.attribute(object, key);
    return value == missing ? fallback : world.source.numeric(value);
}
double located(const World& world, Row object, std::string_view site) {
    Row book = world.attribute(object, "food_by_site_milli");
    if (book == missing) return 0;
    Row value = world.dictionary_find(book, site);
    return value == missing ? 0 : world.source.numeric(value) / 1000.0;
}
void shuffle(std::vector<Row>& rows, Random& random) {
    for (uint32_t count = rows.size(); count > 1; --count) std::swap(rows[count - 1], rows[random.below(count)]);
}
void save_stock(World& world, Row owner, const std::string& site, double units) {
    Row book = world.attribute(owner, "food_by_site_milli");
    if (book == missing) {
        book = world.new_dictionary();
        world.set_attribute(owner, "food_by_site_milli", book);
    }
    Row value = world.source.add_number(0);
    world.source.set_integer(value, std::llround(units * 1000));
    world.dictionary_put(book, site, value);
}
void bind_site(World& world, Row owner, const std::string& site) {
    if (world.attribute(owner, "food_default_site") != missing) return;
    Row book = world.attribute(owner, "food_by_site_milli");
    if (book == missing) {
        book = world.new_dictionary();
        world.set_attribute(owner, "food_by_site_milli", book);
    }
    double units = located(world, owner, site) + located(world, owner, "__unassigned__");
    world.dictionary_erase(book, "__unassigned__");
    world.set_attribute(owner, "food_default_site", world.source.add_text(site));
    save_stock(world, owner, site, units);
}
void record_storage_loss(World& world, Row region, uint64_t turn, std::string source,
                         std::string_view good, std::string_view reason,
                         double quantity, double capacity) {
    Row tile = world.regions.objects[region];
    Row accounts = world.attribute(tile, "food_accounts");
    if (accounts == missing || world.source.is_null(accounts)) {
        accounts = world.new_dictionary();
        world.dictionary_put(accounts, "version", world.source.add_integer(2));
        world.dictionary_put(accounts, "reservations", world.new_dictionary());
        world.dictionary_put(accounts, "events", world.new_list({}));
        world.dictionary_put(accounts, "sequence", world.source.add_integer(0));
        world.set_attribute(tile, "food_accounts", accounts);
    }
    Row sequence = world.dictionary(accounts, "sequence");
    int64_t next = world.source.integer(sequence) + 1;
    world.source.set_integer(sequence, next);
    std::string region_name(world.region_name(region));
    Row event = world.new_dictionary();
    world.dictionary_put(event, "id", world.source.add_text(region_name + ":food:" + std::to_string(next)));
    world.dictionary_put(event, "turn", world.source.add_integer(turn));
    world.dictionary_put(event, "kind", world.source.add_text("storage_loss"));
    world.dictionary_put(event, "good", world.source.add_text(good));
    world.dictionary_put(event, "units", world.source.add_number(quantity));
    world.dictionary_put(event, "source", world.source.add_text(source));
    world.dictionary_put(event, "destination", world.source.add_null());
    world.dictionary_put(event, "reason", world.source.add_text(reason));
    world.dictionary_put(event, "capacity", world.source.add_number(capacity));
    world.dictionary_put(event, "trace_event_id", world.source.add_null());
    world.source.append_child(world.source.field(world.resolve(world.dictionary(accounts, "events")), "items"), event);
}
bool site_present(const World& world, Row owner, const std::string& site) {
    Row book = world.attribute(owner, "food_by_site_milli");
    return book != missing && world.dictionary_find(book, site) != missing;
}
}
InstitutionFood::InstitutionFood(World& world, Funds& accounts) : funds(accounts) {
    refresh(world);
}
void InstitutionFood::refresh(World& world) {
    regions.clear();
    charity_log_opening.clear();
    charity_unmapped_milli.clear();
    government_unmapped_milli.clear();
    selected.clear();
    young.clear();
    flows.clear();
    auto& source = world.source;
    Row goods = source.field(source.root, "goods");
    food_good = prepared_good = UINT32_MAX;
    for (uint32_t i = 0; i < source.nodes[goods].count; ++i) {
        Row item = source.child(goods, i);
        if (source.string(source.field(item, "name")) == "food") food_good = source.integer(source.field(item, "value"));
        if (source.string(source.field(item, "name")) == "prepared_food") prepared_good = source.integer(source.field(item, "value"));
    }
    if (food_good == UINT32_MAX || prepared_good == UINT32_MAX) throw std::runtime_error("Missing public food commodity");
    for (Row row = 0; row < world.regions.objects.size(); ++row) {
        Row object = world.regions.objects[row];
        Region region{};
        region.government = missing;
        region.treasury = missing;
        region.treasury_object = missing;
        region.charity = missing;
        region.charity_account = missing;
        region.charity_object = missing;
        region.name = world.regions.names[row];
        Row buildings = world.attribute(object, "buildings");
        if (buildings != missing && !source.is_null(buildings)) {
            Row items = source.field(world.resolve(buildings), "items");
            for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
                Row building = world.resolve(source.child(items, i));
                if (source.string(world.field(building, "name")) != "granary") continue;
                Row owner = world.attribute(building, "private_owner_id");
                if (owner != missing && !source.is_null(owner)) continue;
                Row efficiency = world.attribute(building, "operational_efficiency");
                if (efficiency != missing && !source.is_null(efficiency))
                    region.granary_capacity += 1200 * std::max(0.0, source.numeric(efficiency));
            }
        }
        Row institutions = world.field(object, "_institutions");
        Row government = world.field(institutions, "gov");
        if (!source.is_null(government)) {
            region.government = world.resolve(government);
            bind_site(world, government, region.name);
            Row treasury = world.resolve(world.field(government, "agent"));
            region.treasury = funds.bind(treasury);
            region.treasury_object = treasury;
            region.treasury_id = source.integer(world.field(treasury, "id"));
            region.food = located(world, government, region.name);
            region.food_site_present = site_present(world, government, region.name);
            region.reserve_target = source.numeric(world.field(government, "target_food_reserve"));
            region.min_coverage = source.numeric(world.field(government, "food_aid_min_coverage"));
            region.max_coverage = source.numeric(world.field(government, "food_aid_max_coverage"));
            region.child_age = source.integer(world.field(government, "child_food_aid_max_age"));
            region.emergency = world.flag(government, "emergency_food_policy");
            Row emergency_target = world.attribute(government, "emergency_meal_target");
            region.emergency_meal_target = emergency_target == missing ? 0 : source.numeric(emergency_target);
            Row levy = world.attribute(government, "food_levy_last_turn");
            Row aid = world.attribute(government, "food_aid_last_turn");
            Row aid_turn = world.attribute(government, "_food_aid_turn");
            region.food_levy_last_turn_present = levy != missing;
            region.food_aid_last_turn_present = aid != missing;
            region.food_levy_last_turn = levy == missing ? 0 : source.numeric(levy);
            region.food_aid_last_turn = aid == missing ? 0 : source.numeric(aid);
            if (aid_turn != missing && !source.is_null(aid_turn)) {
                double turn_value = source.numeric(aid_turn);
                if (turn_value >= 0) region.food_aid_turn = static_cast<uint64_t>(turn_value);
            }
            Row province = world.attribute(object, "province");
            Row seat = world.attribute(object, "_seat_gov_agent");
            region.fiscal_seat = province == missing || source.is_null(province) ||
                                 seat == missing || world.flag(object, "_seat_gov_agent");
        }
        Row charity = world.field(institutions, "charity");
        if (!source.is_null(charity)) {
            region.charity = world.resolve(charity);
            region.charity_object = region.charity;
            region.charity_object = world.resolve(world.field(charity, "agent"));
            region.charity_account = funds.bind(region.charity_object);
            region.charity_id = source.integer(world.field(region.charity_object, "id"));
            bind_site(world, charity, region.name);
            region.charitable_food = located(world, charity, region.name);
            region.charity_site_present = site_present(world, charity, region.name);
            Row log = world.field(charity, "log");
            charity_log_opening.emplace(region.charity, std::make_pair(
                source.integer(world.dictionary(log, "food_distributed")), source.integer(world.dictionary(log, "recipients"))));
        }
        region.granary = optional(world, object, "granary_stock", 25);
        Row handling = world.attribute(object, "granary_handling_capacity");
        Row reserve = world.attribute(object, "granary_emergency_reserve");
        region.emergency_granary_capacity_present = handling != missing;
        region.emergency_granary_reserve_present = reserve != missing;
        if (handling != missing) region.emergency_granary_capacity = source.numeric(handling);
        if (reserve != missing) region.emergency_granary_reserve = source.numeric(reserve);
        Row released_turn = world.attribute(object, "_granary_released_turn");
        Row released_units = world.attribute(object, "_granary_released_units");
        if (released_turn != missing && !source.is_null(released_turn)) {
            double turn_value = source.numeric(released_turn);
            if (turn_value >= 0) region.granary_released_turn = static_cast<uint64_t>(turn_value);
            if (released_units != missing) region.granary_released_units = source.numeric(released_units);
        }
        Row emergency_turn = world.attribute(object, "_granary_emergency_turn");
        if (emergency_turn != missing && !source.is_null(emergency_turn)) {
            double turn_value = source.numeric(emergency_turn);
            if (turn_value >= 0) region.granary_emergency_turn = static_cast<uint64_t>(turn_value);
        }
        Row levy_units = world.attribute(object, "emergency_grain_levy_units");
        region.emergency_grain_levy_units = levy_units == missing ? 0 : source.numeric(levy_units);
        regions.push_back(region);
    }
    auto bind_unmapped_stock = [&](auto& balances, Row owner, double mapped) {
        if (owner == missing) return;
        auto inserted = balances.emplace(owner, 0);
        if (inserted.second) {
            Row book = world.field(owner, "food_by_site_milli");
            Row items = source.field(world.resolve(book), "items");
            for (uint32_t i = 0; i < source.nodes[items].count; ++i)
                inserted.first->second += source.integer(source.child(source.child(items, i), 1));
        }
        inserted.first->second -= std::llround(mapped * 1000);
    };
    for (const auto& region : regions) {
        bind_unmapped_stock(charity_unmapped_milli, region.charity, region.charitable_food);
        bind_unmapped_stock(government_unmapped_milli, region.government, region.food);
    }
    selected.reserve(world.actors.ids.size());
    young.reserve(world.actors.ids.size());
    flows.reserve(world.actors.ids.size() * 2);
}
std::optional<PublicFoodOrder> InstitutionFood::food_market_order(World& world, BankSettlement& banks,
                                                                 Row row, double desired,
                                                                 double price, bool charity, uint64_t turn) {
    const auto& region = regions.at(row);
    Row bank = world.regions.banks[row];
    Row account = charity ? region.charity_account : region.treasury;
    Row object = charity ? region.charity_object : region.treasury_object;
    if (bank == missing || price <= 0 || account == missing) return std::nullopt;
    double stock = charity ? region.charitable_food : region.food;
    double target = charity ? optional(world, region.charity, "_food_target", 50) : region.reserve_target;
    double maximum = charity ? 50 : region.reserve_target * 2;
    if (!charity && region.emergency) {
        double emergency_target = std::max(0.0, std::trunc(region.emergency_meal_target));
        target = std::max(target, emergency_target);
        maximum = std::max(maximum, emergency_target);
        desired = std::max(desired, emergency_target);
    }
    double cash = funds.cash(account), deposit = banks.deposit_balance(bank, object);
    double wealth = cash + deposit;
    if (stock >= maximum || wealth < price) return std::nullopt;
    double quantity = std::min({maximum - stock, python_floor_divide(wealth, price),
                                desired, target - stock});
    if (quantity <= 0) return std::nullopt;
    double shortfall = quantity * price - cash;
    if (shortfall > 0)
        banks.withdraw(world, bank, object, std::min(deposit, shortfall),
                       {row, turn, charity ? "charity_food_purchase" : "government_food_purchase"});
    return PublicFoodOrder{account, object, world.source.integer(world.field(object, "id")), quantity, charity};
}
double InstitutionFood::prepare_emergency_meal_target(World& world, const Nutrition& nutrition, Row row) {
    auto& region = regions.at(row);
    if (!region.emergency || region.government == missing) return 0;
    double target = 0;
    for (Row position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole) || world.has_actor_role(actor, GovernmentRole) ||
            world.actors.military[actor]) continue;
        target += std::max(0.0, nutrition.appetite(actor) - nutrition.food_units(world, actor));
    }
    region.emergency_meal_target = target;
    world.set_attribute(region.government, "emergency_meal_target", world.source.add_number(target));
    return target;
}
void InstitutionFood::settle_food_purchase(World& world, size_t row, const PublicFoodOrder& order,
                                           Row seller, double quantity, double price) {
    if (quantity <= 0 || seller >= world.actors.ids.size() ||
        world.actors.regions[seller] != row || world.flag(world.actors.objects[seller], "is_trader"))
        throw std::runtime_error("Invalid public food purchase");
    auto& region = regions.at(row);
    double amount = quantity * price;
    if (funds.cash(order.account) + 1e-9 < amount ||
        world.actors.inventory[world.actors.inventory_offsets[seller] + food_good] < quantity)
        throw std::runtime_error("Public food purchase exceeds available cash or stock");
    funds.change(order.account, -amount);
    world.change_actor_cash(seller, amount);
    double& seller_stock = stock(world, seller);
    seller_stock = std::round((seller_stock - quantity) * 1000) / 1000;
    world.set_actor_inventory_graph_number(seller, food_good, seller_stock);
    double stored = std::round(quantity * 1000) / 1000;
    if (order.charity) {
        region.charitable_food = std::round((region.charitable_food + stored) * 1000) / 1000;
        region.charity_site_present = true;
        Row purchased = world.dictionary(world.field(region.charity, "log"), "food_purchased");
        world.source.set_number(purchased, world.source.numeric(purchased) + quantity);
    } else {
        region.food = std::round((region.food + stored) * 1000) / 1000;
        region.food_site_present = true;
    }
}
void InstitutionFood::receive_charity_food(World& world, Row row, double quantity) {
    if (quantity <= 0) return;
    auto& region = regions.at(row);
    if (region.charity == missing) return;
    region.charitable_food = std::round((region.charitable_food + quantity) * 1000) / 1000;
    region.charity_site_present = true;
    save_stock(world, region.charity, region.name, region.charitable_food);
    Row purchased = world.dictionary(world.field(region.charity, "log"), "food_purchased");
    world.source.set_number(purchased, world.source.numeric(purchased) + quantity);
}
void InstitutionFood::receive_government_food(World& world, Row row, double quantity) {
    if (quantity <= 0) return;
    auto& region = regions.at(row);
    if (region.government == missing) return;
    region.food = std::round((region.food + quantity) * 1000) / 1000.0;
    region.food_site_present = true;
    save_stock(world, region.government, region.name, region.food);
}
void InstitutionFood::deposit_market_cash(World& world, BankSettlement& banks, Row row, bool charity, uint64_t turn) {
    const auto& region = regions.at(row);
    Row bank = world.regions.banks[row];
    Row object = charity ? region.charity_object : region.treasury_object;
    if (bank == missing || object == missing) return;
    double cash = banks.liquid_cash(world, bank, object);
    if (cash > 0)
        banks.deposit(world, bank, object, cash,
                      {row, turn, charity ? "charity_post_market_cash_sweep" : "government_post_market_cash_sweep"});
}
double& InstitutionFood::stock(World& world, Row actor) const {
    return world.actors.inventory[world.actors.inventory_offsets[actor] + food_good];
}
double InstitutionFood::charitable_stock(const RegionRange& rows) const {
    if (rows.empty() || regions.at(rows.front()).charity == missing) return 0;
    Row owner = regions.at(rows.front()).charity;
    int64_t milli = charity_unmapped_milli.at(owner);
    for (const auto& region : regions) if (region.charity == owner) milli += std::llround(region.charitable_food * 1000);
    return milli / 1000.0;
}
void InstitutionFood::release_granary(World& world, Nutrition&, Row row, uint64_t turn) {
    auto& region = regions[row];
    if (region.government == missing) return;
    auto phase = (turn + world.regions.seasonal_phase_offset[row]) % 10;
    double released = 0;
    if ((phase == 9 || phase == 0 || phase == 1) && region.granary > 2)
        released = std::min({4.0, std::floor(region.granary * 0.20), std::floor(region.granary)});
    region.granary -= released;
    region.food += released;
    if (released > 0) region.food_site_present = true;
    if (released > 0) {
        double prior = region.granary_released_turn == turn ? region.granary_released_units : 0;
        region.granary_released_turn = turn;
        region.granary_released_units = prior + released;
        flows.push_back({"granary_release", row, missing, released});
    }

}
void InstitutionFood::release_emergency_food(World& world, Nutrition& nutrition, Row row, uint64_t turn) {
    auto& region = regions[row];
    if (region.government == missing) return;
    if (region.granary_emergency_turn == turn) return;
    region.granary_emergency_turn = turn;
    uint32_t residents = 0;
    double meal_gap = 0;
    for (Row position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
            || world.has_actor_role(actor, GovernmentRole) || world.actors.military[actor]) continue;
        ++residents;
        double available = std::max(0.0, nutrition.food_units(world, actor)) +
                           std::max(0.0, nutrition.prepared_units(world, actor)) +
                           std::max(0.0, world.actors.emergency_food_units[actor]);
        meal_gap += std::max(0.0, std::ceil(nutrition.appetite(actor) - available));
    }
    double gap = std::max(0.0, meal_gap - region.food);
    double capacity = region.emergency_granary_capacity_present
        ? std::max(0.0, region.emergency_granary_capacity)
        : std::max(4.0, std::ceil(residents * 0.5));
    double reserve = region.emergency_granary_reserve_present
        ? std::max(0.0, std::floor(region.emergency_granary_reserve)) : 0;
    double granary = std::max(0.0, std::floor(region.granary));
    double already = region.granary_released_turn == turn ? region.granary_released_units : 0;
    double requested = region.emergency ? std::min({gap, std::max(0.0, capacity - already),
                                                      std::max(0.0, granary - reserve)}) : 0;
    double units = std::min(std::max(0.0, std::floor(requested)), granary);
    if (units > 0) {
        region.granary -= units;
        region.food += units;
        region.food_site_present = true;
        region.granary_released_turn = turn;
        region.granary_released_units = already + units;
        flows.push_back({"granary_emergency_release", row, missing, units});
    }
    std::string reason = !region.emergency ? "Emergency release disabled" : gap <= 0 ? "Meals covered" :
        granary <= 0 ? "Granary empty" : granary <= reserve ? "Protected grain reserve" :
        capacity < gap ? "Granary handling capacity reached" : "Grain released for meals";
    Row tile = world.regions.objects[row];
    Row status = world.new_dictionary();
    world.dictionary_put(status, "turn", world.source.add_integer(turn));
    world.dictionary_put(status, "gap", world.source.add_number(gap));
    world.dictionary_put(status, "capacity", world.source.add_number(capacity));
    world.dictionary_put(status, "released", world.source.add_number(units));
    world.dictionary_put(status, "reason", world.source.add_text(reason));
    world.set_attribute(tile, "granary_release_status", status);
}
void InstitutionFood::enforce_storage(World& world, const Households& households, const Nutrition& nutrition,
                                      Row row, uint64_t turn) {
    auto& region = regions[row];
    std::string region_name(world.region_name(row));
    constexpr double outdoor_spoilage_rate = 0.25;
    auto overflow_loss = [&](double excess) {
        if (excess <= 0.0) return 0.0;
        const double raw = excess <= 0.01 ? excess : excess * outdoor_spoilage_rate;
        return std::nearbyint(raw * 1000.0) / 1000.0;
    };
    auto consume_institution = [&](double& stock, bool& present, std::string source, double capacity) {
        double quantity = overflow_loss(std::max(0.0, stock - capacity));
        if (quantity <= 0) return;
        stock = std::max(0.0, stock - quantity);
        present = true;
        record_storage_loss(world, row, turn, std::move(source), "food", "institutional_storage_overflow",
                            quantity, capacity);
    };
    std::unordered_map<uint64_t, double> person_farm_storage, operator_farm_storage, private_granaries;
    Row tile = world.regions.objects[row];
    for (Row farm : world.farms.region_rows[row]) {
        uint64_t owner = world.farms.operator_ids[farm];
        double farm_food = world.farms.food_milli[farm] / 1000.0;
        double capacity = std::max(0.0, world.farms.storage_capacity[farm] - farm_food);
        operator_farm_storage[owner] += capacity;
        if (!world.farms.employer_present[farm] || world.farms.employer_is_null[farm])
            person_farm_storage[owner] += capacity;
    }
    Row buildings = world.attribute(tile, "buildings");
    if (buildings != missing && !world.source.is_null(buildings)) {
        Row items = world.source.field(world.resolve(buildings), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row building = world.resolve(world.source.child(items, i));
            if (world.source.string(world.field(building, "name")) != "granary") continue;
            Row owner = world.attribute(building, "private_owner_id");
            if (owner == missing || world.source.is_null(owner)) continue;
            Row efficiency = world.attribute(building, "operational_efficiency");
            if (efficiency != missing && !world.source.is_null(efficiency))
                private_granaries[world.source.integer(owner)] += 1200 * std::max(0.0, world.source.numeric(efficiency));
        }
    }
    const Row begin = world.regions.actor_offsets[row], end = world.regions.actor_offsets[row + 1];
    for (Row position = begin; position < end; ++position) {
        const Row actor = world.regions.actor_roster[position];
        Row object = world.actors.objects[actor];
        bool trader = world.flag(object, "is_trader"), government = world.flag(object, "is_government");
        bool corporation = world.flag(object, "is_corporation");
        double basic = 0;
        uint64_t operator_id = world.actors.ids[actor];
        if (trader) {
            Row max_inventory = world.attribute(object, "max_inventory");
            basic = std::max(80.0, max_inventory == missing || world.source.is_null(max_inventory)
                                      ? 80.0 : world.source.numeric(max_inventory));
        } else if (government) {
            basic = region.granary_capacity;
        } else if (corporation) {
            basic = std::max(20.0, double(world.employee_count(actor)) * 16.0);
            Row owner = world.attribute(object, "owner");
            operator_id = owner == missing || world.source.is_null(owner)
                ? 0 : world.source.integer(world.field(world.resolve(owner), "id"));
        } else if (world.actors.alive[actor]) {
            basic = households.storage_food_need(world, nutrition, actor, turn) * 3;
        }
        double food_capacity = government || trader ? basic : std::max(0.0, basic + private_granaries[world.actors.ids[actor]] +
            (corporation ? operator_farm_storage[operator_id] : person_farm_storage[operator_id]));
        double prepared_capacity = std::max(8.0, basic);
        for (const auto [good, capacity, name] : {std::tuple{food_good, food_capacity, std::string_view("food")},
                                                  std::tuple{prepared_good, prepared_capacity, std::string_view("prepared_food")}}) {
            auto& stock = world.actors.inventory[world.actors.inventory_offsets[actor] + good];
            double loss = overflow_loss(std::max(0.0, stock - capacity));
            if (loss <= 0) continue;
            stock = std::max(0.0, stock - loss);
            record_storage_loss(world, row, turn, std::to_string(world.actors.ids[actor]), name,
                                "uncovered_storage_overflow", loss, capacity);
        }
    }
    // Newborns are not part of the indexed actor columns until the turn
    // boundary, but Python applies food storage limits after household
    // rebuild. Apply the same limit to their graph inventory now.
    for (const auto& [reference, guardian] : households.newborn_entries(row)) {
        Row child = world.resolve(reference);
        Row id_node = world.field(child, "id");
        uint64_t id = world.source.integer(id_node);
        Row need_node = world.attribute(child, "calorie_need_kcal");
        double basic = guardian == missing
            ? std::max(1.0, need_node == missing || world.source.is_null(need_node)
                                ? 1000.0 : world.source.numeric(need_node)) / 500.0
            : households.storage_food_need(world, nutrition, guardian, turn);
        basic *= 3.0;
        double food_capacity = std::max(0.0, basic + private_granaries[id] + person_farm_storage[id]);
        double prepared_capacity = std::max(8.0, basic);
        Row inventory = world.source.field(world.resolve(world.field(child, "inventory")), "items");
        for (const auto [good, capacity, name] : {
                 std::tuple{food_good, food_capacity, std::string_view("food")},
                 std::tuple{prepared_good, prepared_capacity, std::string_view("prepared_food")}}) {
            Row stock = world.source.child(inventory, good);
            double amount = world.source.numeric(stock);
            double loss = overflow_loss(std::max(0.0, amount - capacity));
            if (loss <= 0) continue;
            world.source.set_number(stock, std::max(0.0, amount - loss));
            record_storage_loss(world, row, turn, std::to_string(id), name,
                                "uncovered_storage_overflow", loss, capacity);
        }
    }
    if (region.government != missing) {
        consume_institution(region.food, region.food_site_present,
                            region_name + ":institution:" + std::to_string(region.treasury_id), region.granary_capacity);
    }
    if (region.charity != missing) {
        consume_institution(region.charitable_food, region.charity_site_present,
                            region_name + ":institution:" + std::to_string(region.charity_id), region.granary_capacity);
    }
    double quantity = overflow_loss(std::max(0.0, region.granary - region.granary_capacity));
    if (quantity > 0) {
        region.granary = std::max(0.0, region.granary - quantity);
        record_storage_loss(world, row, turn, region_name + ":public:reserve", "food",
                            "granary_storage_overflow", quantity, region.granary_capacity);
    }
}
bool InstitutionFood::any_emergency_policy() const {
    return std::any_of(regions.begin(), regions.end(), [](const Region& region) {
        return region.emergency && region.government != missing;
    });
}
void InstitutionFood::levy_emergency_food(World& world, Nutrition& nutrition,
                                          const Households& households,
                                          const FarmMarketView& market_farms,
                                          Row row, uint64_t turn) {
    auto& region = regions[row];
    if (!region.emergency || region.government == missing) return;
    double meal_gap = 0;
    for (Row position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole) || world.has_actor_role(actor, GovernmentRole) ||
            world.actors.military[actor]) continue;
        meal_gap += std::max(0.0, nutrition.appetite(actor) - nutrition.food_units(world, actor));
    }
    double needed = std::max(0.0, meal_gap - region.food);
    if (needed <= 0) return;
    struct Donor { Row actor; double surplus; bool corporation; };
    std::vector<Donor> donors;
    for (Row position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, GovernmentRole)
            || world.actors.military[actor]) continue;
        double reserve = protected_food_target(world, households, nutrition, market_farms, actor, true);
        double surplus = std::max(0.0, nutrition.food_units(world, actor) - reserve);
        if (surplus > 0) donors.push_back({actor, surplus, world.has_actor_role(actor, CorporationRole)});
    }
    std::sort(donors.begin(), donors.end(), [&](const Donor& a, const Donor& b) {
        if (a.corporation != b.corporation) return a.corporation > b.corporation;
        if (a.surplus != b.surplus) return a.surplus > b.surplus;
        return world.actors.ids[a.actor] < world.actors.ids[b.actor];
    });
    double inventory_before = region.food;
    for (const Donor& donor : donors) {
        if (needed <= 0) break;
        Row object = world.actors.objects[donor.actor];
        double reserve = protected_food_target(world, households, nutrition, market_farms, donor.actor, true);
        double food = nutrition.food_units(world, donor.actor);
        double cap;
        if (!world.actors.food_levy_cap_present[donor.actor]) {
            double personal_reserve = world.has_actor_role(donor.actor, CorporationRole) ? 0 : nutrition.appetite(donor.actor);
            cap = std::ceil(std::max(0.0, food - personal_reserve) * 0.25);
            world.set_attribute(object, "food_levy_cap_this_turn", world.source.add_number(cap));
        } else cap = world.actors.food_levy_cap_this_turn[donor.actor];
        double levied = world.actors.food_levied_this_turn[donor.actor];
        double taken = std::min({needed, std::max(0.0, food - reserve), std::max(0.0, cap - levied)});
        if (taken <= 0) continue;
        stock(world, donor.actor) -= taken;
        world.set_attribute(object, "food_levied_this_turn", world.source.add_number(levied + taken));
        region.food += taken;
        needed -= taken;
        flows.push_back({"emergency_food_levy", row, donor.actor, taken});
    }
    double collected = region.food - inventory_before;
    if (collected <= 0) return;
    region.food_levy_last_turn += collected;
    region.food_levy_last_turn_present = true;
    region.emergency_grain_levy_units += collected;
    (void)turn;
}
void InstitutionFood::retain_export_food(Row row, int64_t quantity) {
    regions.at(row).granary += quantity;
}
void InstitutionFood::provide_aid(World& world, Nutrition& nutrition, const ActorOrder& order,
                                  Random& random, const Households& households,
                                  const FarmMarketView* market_farms, Row row, uint64_t turn) {
    auto& region = regions[row];
    if (region.government == missing) return;
    if (region.emergency) {
        if (!market_farms) throw std::runtime_error("Emergency food policy requires the native food access view");
        if (region.food_aid_turn != turn) {
            region.food_aid_last_turn = 0;
            region.food_levy_last_turn = 0;
            region.food_aid_last_turn_present = true;
            region.food_levy_last_turn_present = true;
            region.food_aid_turn = turn;
            for (Row position = world.regions.actor_offsets[row]; position < world.regions.actor_offsets[row + 1]; ++position) {
                Row actor = world.regions.actor_roster[position];
                world.set_attribute(world.actors.objects[actor], "food_aid_received_this_turn", world.source.add_number(0));
            }
        }
        levy_emergency_food(world, nutrition, households, *market_farms, row, turn);
        std::vector<Row> needy;
        for (Row i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
            Row actor = order.rows[i];
            if (!world.has_actor_role(actor, CorporationRole) && !world.has_actor_role(actor, GovernmentRole)
                && nutrition.food_units(world, actor) < nutrition.appetite(actor)) needy.push_back(actor);
        }
        std::stable_sort(needy.begin(), needy.end(), [&](Row a, Row b) {
            const double av = world.actors.hungry_steps[a];
            const double bv = world.actors.hungry_steps[b];
            if (av != bv) return av > bv;
            if (nutrition.reserve(a) != nutrition.reserve(b)) return nutrition.reserve(a) < nutrition.reserve(b);
            if (nutrition.food_units(world, a) != nutrition.food_units(world, b))
                return nutrition.food_units(world, a) < nutrition.food_units(world, b);
            return world.actors.ids[a] < world.actors.ids[b];
        });
        double total = 0;
        for (Row actor : needy) {
            if (region.food <= 0) break;
            double given = std::min(std::max(0.0, nutrition.appetite(actor) - nutrition.food_units(world, actor)), region.food);
            if (given <= 0) continue;
            region.food -= given;
            stock(world, actor) += given;
            double prior = world.actors.food_aid_received_this_turn[actor];
            world.set_attribute(world.actors.objects[actor], "food_aid_received_this_turn",
                                world.source.add_number(prior + given));
            total += given;
            flows.push_back({"public_food_aid", row, actor, given});
        }
        region.food_aid_last_turn += total;
        region.food_aid_last_turn_present = true;
    } else {
    selected.clear(); young.clear();
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        if (world.has_actor_role(actor, CorporationRole) || world.has_actor_role(actor, GovernmentRole)) continue;
        if (nutrition.hunger(actor) > 0) selected.push_back(actor);
        if (world.has_actor_role(actor, NativeChildRole) && turn - world.actors.birth_round[actor] <= region.child_age
            && nutrition.hunger(actor) == 0) young.push_back(actor);
    }
    for (Row actor : young) {
        if (region.food < 1) break;
        region.food -= 1;
        stock(world, actor) += 1;
        flows.push_back({"child_food_aid", row, actor, 1});
    }
    if (region.food > 0 && !selected.empty()) {
        double price = world.region_opening_value(row, RegionOpeningValue::FoodPrice);
        double excess_cash = std::max(0.0, funds.cash(region.treasury) - region.reserve_target * price);
        double surplus = region.food + excess_cash / std::max(0.01, price);
        double capacity = std::max(1.0, selected.size() * region.max_coverage);
        double coverage = region.min_coverage + (region.max_coverage - region.min_coverage) * (1 - std::exp(-surplus / capacity));
        double requested = std::max(1.0, std::floor(selected.size() * coverage));
        auto count = static_cast<size_t>(std::min({requested, region.food, double(selected.size())}));
        if (count < selected.size()) shuffle(selected, random);
        for (size_t i = 0; i < count; ++i) {
            Row actor = selected[i];
            region.food -= 1;
            stock(world, actor) += 1;
            flows.push_back({"public_food_aid", row, actor, 1});
        }
    }
    }
    if (region.charitable_food <= 0) return;
    selected.clear(); young.clear();
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        if (world.has_actor_role(actor, CorporationRole) || world.has_actor_role(actor, GovernmentRole)
            || !world.actors.alive[actor] || world.actors.military[actor]) continue;
        if (nutrition.hunger(actor) > 0) selected.push_back(actor);
        // Charity uses Agent.age(), unlike the occupation lifecycle clock.
        if (turn - world.actors.birth_round[actor] <= 10 && nutrition.hunger(actor) == 0) young.push_back(actor);
    }
    auto count = std::max<size_t>(1, selected.size() / 3);
    if (selected.size() > count) { shuffle(selected, random); selected.resize(count); }
    selected.insert(selected.end(), young.begin(), young.end());
    for (Row actor : selected) {
        if (region.charitable_food < 1) break;
        region.charitable_food -= 1;
        ++region.charity_distributed;
        stock(world, actor) += 1;
        flows.push_back({"charity_food_aid", row, actor, 1});
    }
}
void InstitutionFood::distribute_welfare(World& world, Nutrition& nutrition, const ActorOrder& order,
                                         Row row, uint64_t turn, BankSettlement* banks) {
    auto& region = regions[row];
    if (region.government == missing) return;
    Row tile = world.regions.objects[row];
    auto& source = world.source;
    double price = world.region_opening_value(row, RegionOpeningValue::FoodPrice);
    double reserve = region.reserve_target * price * 2;
    const bool policy_mode = world.flag(tile, "era1_2_tech_enabled");

    selected.clear();
    size_t living_pop = 0;
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
            || world.has_actor_role(actor, GovernmentRole)) continue;
        ++living_pop;
        if (nutrition.hunger(actor) > 0)
            selected.push_back(actor);
    }
    if (selected.empty()) return;

    double excess = std::max(0.0, funds.cash(region.treasury) - reserve);
    if (policy_mode) {
        // Policy-driven welfare trigger: activate deposit-backed relief when hungry share >= 5%
        // (configurable by Parliament via welfare_hunger_trigger_pct) or unrest is elevated.
        double hunger_trigger = 0.05;
        if (Row ht = world.attribute(tile, "welfare_hunger_trigger_pct"); ht != missing && !source.is_null(ht))
            hunger_trigger = std::clamp(source.numeric(ht), 0.0, 1.0);
        if (Row nat = world.attribute(tile, "owner_nation"); nat != missing && !source.is_null(nat)) {
            if (Row nht = world.attribute(world.resolve(nat), "welfare_hunger_trigger_pct");
                nht != missing && !source.is_null(nht))
                hunger_trigger = std::clamp(source.numeric(nht), 0.0, 1.0);
        }
        double unrest_trigger = 0.40;
        double unrest = 0.0;
        if (Row ur = world.attribute(tile, "unrest_level"); ur != missing && !source.is_null(ur))
            unrest = std::max(0.0, source.numeric(ur));
        const double hunger_pct = double(selected.size()) / double(std::max<size_t>(1, living_pop));
        const bool revolt_active = !world.regions.pollution_revolt_ids[row].empty();
        const bool policy_triggered = (hunger_pct >= hunger_trigger) || (unrest >= unrest_trigger) || revolt_active;
        if (!policy_triggered && excess <= 0.0) return;

        const double per_person_cap = std::max(1.0, 3.5 * std::max(0.25, price));
        const double target_payout = double(selected.size()) * per_person_cap;
        if (policy_triggered && excess < target_payout && banks != nullptr) {
            const Row bank = world.regions.banks[row];
            if (bank != missing && !banks->is_frozen(bank)) {
                const double dep_avail = std::max(0.0, banks->accessible_deposits(bank, region.treasury_object) - reserve);
                const double need = std::min(dep_avail, target_payout - excess);
                if (need > 0.0) {
                    const double drawn = banks->withdraw(world, bank, region.treasury_object, need,
                                                         {row, turn, "policy_welfare_relief"});
                    excess += drawn;
                }
            }
        }
        if (excess <= 0.0) return;
        excess = std::min(excess, target_payout);
    } else {
        if (excess <= 0) return;
    }

    double amount = excess / selected.size(), total = 0;
    for (Row actor : selected) {
        world.change_actor_cash(actor, amount);
        total += amount;
        flows.push_back({"welfare_payment", row, actor, amount});
    }
    funds.change(region.treasury, -total);
    uint64_t treasury_id = source.integer(world.field(region.treasury_object, "id"));
    Row currency = world.attribute(tile, "home_currency");
    if (currency == missing || source.is_null(currency) || source.string(currency).empty())
        currency = source.add_text("local_currency");
    std::string operation_prefix = "public-benefit:" + region.name + ":" + std::to_string(turn) +
                                   ":welfare_payment:" + std::to_string(treasury_id) + ":";
    for (Row actor : selected) {
        uint64_t recipient = world.actors.ids[actor];
        EconomicEvent event{"welfare_payment", turn, treasury_id, recipient};
        event.amount = amount;
        event.currency = currency;
        event.source = source.add_text(operation_prefix + std::to_string(recipient));
        event.detail = economic_event_detail(world, {
            {"minimum_reserve", source.add_number(reserve)},
            {"eligible_starving", source.add_integer(selected.size())},
            {"government", world.field(region.government, "name")},
        });
        record_economic_event(world, tile, event);
    }
}
void InstitutionFood::save(World& world) {
    std::unordered_map<Row, uint64_t> distributed;
    for (Row row = 0; row < regions.size(); ++row) {
        auto& region = regions[row];
        world.set_attribute(world.regions.objects[row], "emergency_grain_levy_units",
                            world.source.add_number(region.emergency_grain_levy_units));
        if (region.government == missing) continue;
        if (region.food_site_present) save_stock(world, region.government, region.name, region.food);
        if (region.food_levy_last_turn_present)
            world.set_attribute(region.government, "food_levy_last_turn",
                                world.source.add_number(region.food_levy_last_turn));
        if (region.food_aid_last_turn_present)
            world.set_attribute(region.government, "food_aid_last_turn",
                                world.source.add_number(region.food_aid_last_turn));
        if (region.food_aid_turn != UINT64_MAX)
            world.set_attribute(region.government, "_food_aid_turn",
                                world.source.add_integer(int64_t(region.food_aid_turn)));
        if (region.charity != missing) {
            if (region.charity_site_present) save_stock(world, region.charity, region.name, region.charitable_food);
            distributed[region.charity] += region.charity_distributed;
        }
        Row value = world.source.add_number(region.granary);
        world.set_attribute(world.regions.objects[row], "granary_stock", value);
        if (region.granary_released_turn != UINT64_MAX) {
            world.set_attribute(world.regions.objects[row], "_granary_released_turn",
                                world.source.add_integer(int64_t(region.granary_released_turn)));
            world.set_attribute(world.regions.objects[row], "_granary_released_units",
                                world.source.add_number(region.granary_released_units));
        }
        if (region.granary_emergency_turn != UINT64_MAX)
            world.set_attribute(world.regions.objects[row], "_granary_emergency_turn",
                                world.source.add_integer(int64_t(region.granary_emergency_turn)));
    }
    for (const auto& entry : distributed) {
        Row log = world.field(entry.first, "log");
        const auto& initial = charity_log_opening.at(entry.first);
        world.source.set_integer(world.dictionary(log, "food_distributed"), initial.first + entry.second);
        world.source.set_integer(world.dictionary(log, "recipients"), initial.second + entry.second);
    }
}
}
