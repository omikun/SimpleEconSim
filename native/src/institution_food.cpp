#include "institution_food.hpp"
#include "economic_ledger.hpp"
#include "python_floor_divide.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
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
bool site_present(const World& world, Row owner, const std::string& site) {
    Row book = world.attribute(owner, "food_by_site_milli");
    return book != missing && world.dictionary_find(book, site) != missing;
}
}
InstitutionFood::InstitutionFood(World& world, Funds& accounts) : funds(accounts) {
    auto& source = world.source;
    Row goods = source.field(source.root, "goods");
    food_good = UINT32_MAX;
    for (uint32_t i = 0; i < source.nodes[goods].count; ++i) {
        Row item = source.child(goods, i);
        if (source.string(source.field(item, "name")) == "food") food_good = source.integer(source.field(item, "value"));
    }
    if (food_good == UINT32_MAX) throw std::runtime_error("Missing public food commodity");
    for (Row row = 0; row < world.regions.objects.size(); ++row) {
        Row object = world.regions.objects[row];
        Region region{};
        region.government = missing;
        region.treasury = missing;
        region.treasury_object = missing;
        region.charity = missing;
        region.charity_account = missing;
        region.charity_object = missing;
        region.name = source.string(world.field(object, "name"));
        Row institutions = world.field(object, "_institutions");
        Row government = world.field(institutions, "gov");
        if (!source.is_null(government)) {
            region.government = world.resolve(government);
            bind_site(world, government, region.name);
            Row treasury = world.resolve(world.field(government, "agent"));
            region.treasury = funds.bind(treasury);
            region.treasury_object = treasury;
            region.food = located(world, government, region.name);
            region.food_site_present = site_present(world, government, region.name);
            region.reserve_target = source.numeric(world.field(government, "target_food_reserve"));
            region.min_coverage = source.numeric(world.field(government, "food_aid_min_coverage"));
            region.max_coverage = source.numeric(world.field(government, "food_aid_max_coverage"));
            region.child_age = source.integer(world.field(government, "child_food_aid_max_age"));
            region.emergency = world.flag(government, "emergency_food_policy");
            Row province = world.attribute(object, "province");
            Row seat = world.attribute(object, "_seat_gov_agent");
            region.fiscal_seat = province == missing || source.is_null(province) ||
                                 seat == missing || world.flag(object, "_seat_gov_agent");
            if (region.emergency) throw std::runtime_error("Emergency levy policy requires its native settlement implementation");
        }
        Row charity = world.field(institutions, "charity");
        if (!source.is_null(charity)) {
            region.charity = world.resolve(charity);
            region.charity_object = region.charity;
            region.charity_object = world.resolve(world.field(charity, "agent"));
            region.charity_account = funds.bind(region.charity_object);
            bind_site(world, charity, region.name);
            region.charitable_food = located(world, charity, region.name);
            region.charity_site_present = site_present(world, charity, region.name);
            Row log = world.field(charity, "log");
            charity_log_opening.emplace(region.charity, std::make_pair(
                source.integer(world.dictionary(log, "food_distributed")), source.integer(world.dictionary(log, "recipients"))));
        }
        region.granary = optional(world, object, "granary_stock", 25);
        region.phase_offset = optional(world, object, "seasonal_phase_offset", 0);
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
    for (Row object : world.actors.objects) {
        corporations.push_back(world.flag(object, "is_corporation"));
        military.push_back(world.flag(object, "military_unit_id"));
        candidates.push_back(!corporations.back() && !world.flag(object, "is_government"));
        children.push_back(world.flag(object, "is_native_child"));
        birth_turns.push_back(source.numeric(world.field(object, "birth_round")));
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
    world.actors.cash[seller] += amount;
    world.actors.cash_floating[seller] = 1;
    double& seller_stock = stock(world, seller);
    seller_stock = std::round((seller_stock - quantity) * 1000) / 1000;
    Row cash = world.field(world.actors.objects[seller], "cash");
    Row inventory = world.source.field(world.resolve(world.field(world.actors.objects[seller], "inventory")), "items");
    world.source.set_number(cash, world.actors.cash[seller]);
    world.source.set_number(world.source.child(inventory, food_good), seller_stock);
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
double InstitutionFood::charitable_stock(const std::vector<Row>& rows) const {
    if (rows.empty() || regions.at(rows.front()).charity == missing) return 0;
    Row owner = regions.at(rows.front()).charity;
    int64_t milli = charity_unmapped_milli.at(owner);
    for (const auto& region : regions) if (region.charity == owner) milli += std::llround(region.charitable_food * 1000);
    return milli / 1000.0;
}
void InstitutionFood::release_granary(World&, Nutrition&, Row row, uint64_t turn) {
    auto& region = regions[row];
    if (region.government == missing) return;
    auto phase = (turn + region.phase_offset) % 10;
    double released = 0;
    if ((phase == 9 || phase == 0 || phase == 1) && region.granary > 2)
        released = std::min({4.0, std::floor(region.granary * 0.20), std::floor(region.granary)});
    region.granary -= released;
    region.food += released;
    if (released > 0) region.food_site_present = true;
    if (released > 0) flows.push_back({"granary_release", row, missing, released});

}
void InstitutionFood::retain_export_food(Row row, int64_t quantity) {
    regions.at(row).granary += quantity;
}
void InstitutionFood::provide_aid(World& world, Nutrition& nutrition, const ActorOrder& order,
                                  Random& random, Row row, uint64_t turn) {
    auto& region = regions[row];
    if (region.government == missing) return;
    selected.clear(); young.clear();
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        if (!candidates[actor]) continue;
        if (nutrition.hunger(actor) > 0) selected.push_back(actor);
        if (children[actor] && turn - birth_turns[actor] <= region.child_age && nutrition.hunger(actor) == 0) young.push_back(actor);
    }
    for (Row actor : young) {
        if (region.food < 1) break;
        region.food -= 1;
        stock(world, actor) += 1;
        flows.push_back({"child_food_aid", row, actor, 1});
    }
    if (region.food > 0 && !selected.empty()) {
        double price = world.source.numeric(world.field(world.regions.objects[row], "food_price"));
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
    if (region.charitable_food <= 0) return;
    selected.clear(); young.clear();
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        if (!candidates[actor] || !world.actors.alive[actor] || military[actor]) continue;
        if (nutrition.hunger(actor) > 0) selected.push_back(actor);
        // Charity uses Agent.age(), unlike the occupation lifecycle clock.
        if (turn - birth_turns[actor] <= 10 && nutrition.hunger(actor) == 0) young.push_back(actor);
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
                                         Row row, uint64_t turn) {
    auto& region = regions[row];
    if (region.government == missing) return;
    Row tile = world.regions.objects[row];
    auto& source = world.source;
    double price = source.numeric(world.field(tile, "food_price"));
    double reserve = region.reserve_target * price * 2;
    double excess = std::max(0.0, funds.cash(region.treasury) - reserve);
    if (excess <= 0) return;
    selected.clear();
    for (auto i = world.regions.actor_offsets[row]; i < world.regions.actor_offsets[row + 1]; ++i) {
        Row actor = order.rows[i];
        if (nutrition.hunger(actor) > 0 && !corporations[actor]) selected.push_back(actor);
    }
    if (selected.empty()) return;
    double amount = excess / selected.size(), total = 0;
    for (Row actor : selected) {
        world.actors.cash[actor] += amount;
        world.actors.cash_floating[actor] = true;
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
        if (region.government == missing) continue;
        if (region.food_site_present) save_stock(world, region.government, region.name, region.food);
        if (region.charity != missing) {
            if (region.charity_site_present) save_stock(world, region.charity, region.name, region.charitable_food);
            distributed[region.charity] += region.charity_distributed;
        }
        Row value = world.source.add_number(region.granary);
        world.set_attribute(world.regions.objects[row], "granary_stock", value);
    }
    for (const auto& entry : distributed) {
        Row log = world.field(entry.first, "log");
        const auto& initial = charity_log_opening.at(entry.first);
        world.source.set_integer(world.dictionary(log, "food_distributed"), initial.first + entry.second);
        world.source.set_integer(world.dictionary(log, "recipients"), initial.second + entry.second);
    }
}
}
