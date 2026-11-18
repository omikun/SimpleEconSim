#include "meal_orders.hpp"
#include "local_goods_market.hpp"
#include "market_food.hpp"
#include "market_quotes.hpp"
#include "python_floor_divide.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace coc {
namespace {
std::string_view good_name(const World& world, Row value) {
    return value == missing || world.source.is_null(value) ? std::string_view{} :
           world.source.string(world.source.field(value, "name"));
}
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
double recipe_number(const World& world, Row recipe, std::string_view key, double fallback = 0) {
    Row value = world.dictionary_find(recipe, key);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
}
MealOrders generate_meal_orders(World& world, const ActorOrder& order,
                                const Households& households, const Nutrition& nutrition,
                                const FarmMarketView& farms, BankSettlement& banks,
                                Row region, double reference, uint32_t food_good, FoodAuction phase, uint64_t turn) {
    if (!std::isfinite(reference) || reference <= 0) throw std::runtime_error("Invalid food reference price");
    Row tile = world.regions.objects.at(region), bank = world.regions.banks.at(region);
    if (bank == missing) throw std::runtime_error("Food market requires a regional bank");
    auto& source = world.source;
    Row recipes = source.field(world.resolve(world.field(tile, "recipes")), "items");
    std::unordered_map<std::string, Row> by_good;
    for (uint32_t i = 0; i < source.nodes[recipes].count; ++i) {
        Row pair = source.child(recipes, i);
        by_good.emplace(std::string(good_name(world, source.child(pair, 0))), source.child(pair, 1));
    }
    auto recipe_number = [&](Row recipe, std::string_view key, double fallback = 0.0) {
        Row value = world.dictionary_find(recipe, key);
        return value == missing || source.is_null(value) ? fallback : source.numeric(value);
    };
    double max_inventory = recipe_number(by_good.at("food"), "maxinv", 10);
    double lower = number(world, tile, "ASK_URGENCY_MIN", .7);
    double upper = number(world, tile, "ASK_URGENCY_MAX", 1.8);
    MealOrders result;
    bool early = phase == FoodAuction::BeforePayroll;
    result.first_actor = world.regions.actor_offsets[region];
    result.food_good = food_good;
    if (early && food_good != missing)
        result.trader_food_targets.resize(world.regions.actor_offsets[region + 1] - result.first_actor);
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i], object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "military_unit_id")) continue;
        bool government = world.flag(object, "is_government");
        if (government && !early) continue;
        bool company = world.flag(object, "is_corporation"), trader = world.flag(object, "is_trader");
        bool closed = world.flag(object, "business_closed");
        if (company && closed && !early) continue;
        std::string output(good_name(world, world.field(object, "output")));
        auto found = by_good.find(output);
        Row recipe = found == by_good.end() ? missing : found->second;
        double input_units = recipe == missing ? 0 : recipe_number(recipe, "numInput");
        Row input = recipe == missing ? missing : world.dictionary_find(recipe, "input");
        bool food_input = good_name(world, input) == "food";
        Row employer = world.field(object, "employer");
        double seed = farms.seed_gap(actor);
        double independent_inputs = seed + (source.is_null(employer) && food_input ? 2 * std::max(0.0, input_units) : 0);
        double stock = nutrition.food_units(world, actor), quantity = 0, protected_food = 0;
        double ceiling = std::numeric_limits<double>::infinity();
        double budget = world.actors.cash[actor];
        auto fund = [&](double desired_cash) {
            double withdrawal = std::min(banks.deposit_balance(bank, object), std::max(0.0, desired_cash - budget));
            if (withdrawal > 0) banks.withdraw(world, bank, object, withdrawal, {region, turn, "fund_market_bid"});
        };
        if (early) {
            budget = number(world, object, "remainingCash", budget);
            fund(16 * reference);
        }
        if (government) {
            if (source.is_null(employer) && stock >= 1)
                result.sellers.push_back({actor, world.actors.ids[actor], int64_t(stock), std::max(.05, reference)});
            continue;
        }
        if (!company) {
            auto demand = households.demand(world, nutrition, actor, farms.reserve_turns(actor));
            if (early) {
                auto meal = households.demand(world, nutrition, actor, 0);
                quantity = production_food_bid(meal, stock, independent_inputs, reference, budget);
                if (trader && quantity > 0) {
                    ceiling = market_resale_limit(world, region, object, "food");
                    if (!result.trader_food_targets.empty())
                        result.trader_food_targets[actor - result.first_actor] = demand.target;
                }
            } else {
                world.set_attribute(object, "remainingCash", source.add_number(budget));
                fund(reference * 1.75 * demand.desired);
                quantity = household_food_bid(demand, independent_inputs, reference, world.actors.cash[actor], true).quantity;
            }
            protected_food = protected_household_food(demand, stock, independent_inputs);
        } else {
            Row employees = source.field(world.resolve(world.field(object, "employees")), "items");
            double inputs = food_input ? 2 * std::max(0.0, input_units) * (1 + source.nodes[employees].count) : 0;
            bool store = world.flag(object, "company_store_enabled");
            Row mode = world.attribute(object, "pay_mode");
            store = store || (mode != missing && !source.is_null(mode) && source.string(mode) == "scrip");
            double meals = 0; size_t workers = 0;
            for (uint32_t e = 0; e < source.nodes[employees].count; ++e) {
                Row worker = world.resolve(source.child(employees, e));
                auto it = std::find(world.actors.objects.begin(), world.actors.objects.end(), worker);
                if (it == world.actors.objects.end()) continue;
                Row w = it - world.actors.objects.begin();
                if (!world.actors.alive[w] || world.actors.employers[w] != actor) continue;
                ++workers; if (store) meals += nutrition.appetite(w);
            }
            protected_food = std::ceil(inputs + meals + std::max(0.0, number(world, object, "contracted_food_units")) * workers + seed);
            if (early) {
                quantity = std::min(std::max(0.0, protected_food - stock),
                    python_floor_divide(std::max(0.0, budget), reference * 1.75));
                double output_units = recipe == missing ? 0 : recipe_number(recipe, "production");
                if (food_input && input_units > 0 && output_units > 0) {
                    double payroll = std::max(0.0, number(world, object, "wage") * source.nodes[employees].count);
                    ceiling = std::max(0.0, (output_units * recipe_number(recipe, "price") - payroll) / input_units);
                }
            }
        }
        if (closed) quantity = 0;
        int64_t bid = static_cast<int64_t>(quantity);
        if (bid > 0) {
            if (early) {
                double reserved = std::min(std::max(0.0, budget), bid * reference * 1.75);
                world.set_attribute(object, "remainingCash", source.add_number(budget - reserved));
            }
            result.buyers.push_back({actor, world.actors.ids[actor], bid, ceiling, world.actors.cash[actor]});
        }
        if (trader) {
            if (early || bid > 0 || reference <= market_foreign_sale_value(world, region, object, "food")) continue;
            Row wallet = source.field(world.resolve(world.field(object, "inventory_export")), "items");
            Row goods = source.field(source.root, "goods");
            double export_food = 0;
            for (uint32_t g = 0; g < source.nodes[goods].count; ++g) {
                Row entry = source.child(goods, g);
                if (source.string(source.field(entry, "name")) == "food" &&
                    source.numeric(source.child(wallet, source.integer(source.field(entry, "value")))) > 0)
                    export_food = source.numeric(source.child(wallet, source.integer(source.field(entry, "value"))));
            }
            if (export_food > 0)
                result.sellers.push_back({actor, world.actors.ids[actor], int64_t(export_food), reference,
                                          false, true});
            continue;
        }
        double offered = food_surplus(stock, protected_food);
        if (offered > 0 && (early || bid == 0)) {
            double limit = output == "food" ? market_ask_terms(reference, stock, max_inventory,
                nutrition.hunger(actor), lower, upper).price : early ? std::max(.05, reference) : reference;
            result.sellers.push_back({actor, world.actors.ids[actor], int64_t(offered), limit});
        }
    }
    if (food_good != missing && (!early || world.regional_trade_enabled)) {
        try {
            auto imports = delivered_import_orders(world, order, tile, food_good, "food", reference);
            result.sellers.insert(result.sellers.end(), imports.begin(), imports.end());
        } catch (const std::exception& error) {
            throw std::runtime_error("Food import order generation failed: " + std::string(error.what()));
        }
    }
    if (!early) quote_meal_bids(world, nutrition, result, reference, phase);
    return result;
}

void quote_meal_bids(const World& world, const Nutrition& nutrition, MealOrders& orders,
                     double reference, FoodAuction phase) {
    bool early = phase == FoodAuction::BeforePayroll;
    int64_t asks = 0, bids = 0;
    for (const auto& seller : orders.sellers) asks += seller.quantity;
    for (const auto& buyer : orders.buyers) bids += buyer.quantity;
    double ratio = early ? (asks > 0 ? static_cast<double>(bids) / asks : bids > 0 ? 5 : 1) : 2;
    for (auto& buyer : orders.buyers) {
        bool person = !world.flag(world.actors.objects[buyer.actor], "is_corporation");
        double ceiling = market_base_bid_limit(reference, ratio, nutrition.hunger(buyer.actor), person);
        buyer.limit = std::min(buyer.limit, ceiling);
        if (!early) buyer.limit = std::min(buyer.limit, std::max(0.0, buyer.available_cash) / buyer.quantity);
    }
}
double protected_food_target(const World& world, const Households& households,
                             const Nutrition& nutrition, const FarmMarketView& farms, Row actor,
                             bool emergency) {
    Row object = world.actors.objects.at(actor), region = world.actors.regions[actor];
    double stock = nutrition.food_units(world, actor);
    double protected_food = 0;
    if (world.flag(object, "is_corporation")) {
        Row recipe = world.field(world.regions.objects[region], "recipes");
        std::string output(good_name(world, world.field(object, "output")));
        Row output_recipe = missing;
        Row recipes = world.source.field(world.resolve(recipe), "items");
        for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
            Row pair = world.source.child(recipes, i);
            if (good_name(world, world.source.child(pair, 0)) == output) { output_recipe = world.source.child(pair, 1); break; }
        }
        double inputs = 0;
        if (output_recipe != missing && good_name(world, world.dictionary_find(output_recipe, "input")) == "food")
            inputs = 2 * recipe_number(world, output_recipe, "numInput");
        Row employees = world.source.field(world.resolve(world.field(object, "employees")), "items");
        inputs *= 1 + world.source.nodes[employees].count;
        double meals = 0;
        Row mode = world.attribute(object, "pay_mode");
        bool store = world.flag(object, "company_store_enabled") ||
            (mode != missing && !world.source.is_null(mode) && world.source.string(mode) == "scrip");
        if (store) for (uint32_t i = 0; i < world.source.nodes[employees].count; ++i) {
            Row employee = world.resolve(world.source.child(employees, i));
            auto found = std::find(world.actors.objects.begin(), world.actors.objects.end(), employee);
            if (found == world.actors.objects.end()) continue;
            Row worker = Row(found - world.actors.objects.begin());
            if (world.actors.alive[worker] && world.actors.employers[worker] == actor) meals += nutrition.appetite(worker);
        }
        protected_food = std::ceil(inputs + meals +
            std::max(0.0, number(world, object, "contracted_food_units")) * world.source.nodes[employees].count +
            farms.seed_gap(actor));
    } else {
        double reserve = emergency ? 0 : farms.reserve_turns(actor);
        auto demand = households.demand(world, nutrition, actor, reserve);
        double independent = farms.seed_gap(actor);
        Row recipe = world.field(world.regions.objects[region], "recipes");
        std::string output(good_name(world, world.field(object, "output")));
        Row output_recipe = missing;
        Row recipes = world.source.field(world.resolve(recipe), "items");
        for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
            Row pair = world.source.child(recipes, i);
            if (good_name(world, world.source.child(pair, 0)) == output) { output_recipe = world.source.child(pair, 1); break; }
        }
        Row employer = world.field(object, "employer");
        if ((employer == missing || world.source.is_null(employer)) && output_recipe != missing &&
            good_name(world, world.dictionary_find(output_recipe, "input")) == "food")
            independent += 2 * recipe_number(world, output_recipe, "numInput");
        double other_food = demand.available - std::max(0.0, stock);
        protected_food = std::max(0.0, demand.target + independent - other_food);
    }
    return std::max(0.0, protected_food);
}
double public_food_surplus(const World& world, const Households& households,
                           const Nutrition& nutrition, const FarmMarketView& farms, Row actor,
                           bool emergency) {
    Row object = world.actors.objects.at(actor);
    if (!world.actors.alive[actor] || world.flag(object, "is_government") ||
        world.flag(object, "is_trader")) return 0;
    double stock = nutrition.food_units(world, actor);
    return std::max(0.0, std::floor(stock - protected_food_target(world, households, nutrition, farms,
                                                                  actor, emergency)));
}
MarketClearResult clear_meal_orders(World& world, MealOrders orders,
                                   WorldMarketSettlement& settlement,
                                   RecordWriter* evidence, uint64_t turn, MarketResults* results) {
    int64_t total_bids = 0;
    for (auto& bid : orders.buyers) {
        if (bid.quantity > INT64_MAX - total_bids) throw std::runtime_error("Food market bid total overflow");
        total_bids += bid.quantity;
        if (bid.quantity > 0)
            bid.limit = std::min(bid.limit, std::max(0.0, world.actors.cash[bid.actor]) / bid.quantity);
    }
    try { return clear_local_live(std::move(orders.sellers), std::move(orders.buyers), total_bids,
        [&](Row actor) { return std::max(0.0, world.actors.cash.at(actor)); },
        [&](const MarketFill& fill) {
            double buyer_before = world.actors.cash[fill.buyer];
            double seller_before = world.actors.cash[fill.seller];
            double receipt;
            double keep = 0;
            if (!orders.trader_food_targets.empty()) {
                double target = orders.trader_food_targets[fill.buyer - orders.first_actor];
                keep = target - world.actors.inventory[world.actors.inventory_offsets[fill.buyer] + orders.food_good];
            }
            try { receipt = settlement.settle(fill, turn, keep); }
            catch (const std::exception& error) {
                throw std::runtime_error("Food fill settlement failed for buyer " +
                    std::to_string(fill.buyer_id) + " seller " + std::to_string(fill.seller_id) +
                    " imported=" + std::to_string(fill.imported) + ": " + error.what());
            }
            try {
                if (results) results->sale(world, fill.buyer, fill.seller,
                                           fill.quantity * fill.unit_price,
                                           receipt, false, fill.imported);
            } catch (const std::exception& error) {
                throw std::runtime_error("Food market results failed: " + std::string(error.what()));
            }
            if (evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"market_sale\",\"region\":"
                << world.actors.regions[fill.buyer] << ",\"good\":\"food\",\"purpose\":\"consumption\",\"buyer_id\":"
                << fill.buyer_id << ",\"seller_id\":" << fill.seller_id << ",\"quantity\":" << fill.quantity
                << ",\"unit_price\":" << fill.unit_price << ",\"paid\":" << fill.quantity * fill.unit_price
                << ",\"buyer_cash_before\":" << buyer_before << ",\"buyer_cash_after\":" << world.actors.cash[fill.buyer]
                << ",\"seller_cash_before\":" << seller_before << ",\"seller_cash_after\":" << world.actors.cash[fill.seller] << "}\n";
        }); }
    catch (const std::exception& error) {
        throw std::runtime_error("Food local auction failed: " + std::string(error.what()));
    }
}
}
