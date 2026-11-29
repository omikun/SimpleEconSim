#include "market_finance.hpp"
#include "market_credit.hpp"
#include "market_outlook.hpp"
#include "gameplay_schema.hpp"
#include "work_allocation.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace coc {
namespace {
double attr(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row cell = world.attribute(object, name);
    return cell == missing || world.source.is_null(cell) ? fallback : world.source.numeric(cell);
}
std::string name_of(const World& world, Row value) {
    return value == missing || world.source.is_null(value) ? "" : std::string(world.source.string(world.source.field(value, "name")));
}
double price(const World& world, Row region, std::string_view name) {
    Row recipe = world.region_recipe(region, world.commodity_id(name));
    return recipe == missing ? 0 : world.source.numeric(world.dictionary(recipe, "price"));
}
}
void prepare_market_finance(World& world, BankSettlement& banks, const ActorOrder& order,
                            const CashObligations& obligations,
                            const Households& households, const Nutrition& nutrition,
                            const Consumption& consumption, const WorkAllocation& work,
                            Row region, uint64_t turn,
                            double cost_of_living, RecordWriter* evidence, MarketResults* results,
                            const MarketSales* sales) {
    Row bank = world.regions.banks.at(region);
    if (bank == missing) throw std::runtime_error("Market financing requires a bank");
    double food = price(world, region, "food"), goods = food + price(world, region, "wood") + price(world, region, "furniture");
    auto borrow = [&](Row actor, double requested) {
        if (requested <= 0 || banks.lending_capacity(bank) <= 0) return 0.0;
        Row object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "business_closed")) return 0.0;
        int used = results ? int(results->loss_turns(actor)) :
                   std::max(0, int(attr(world, object, "credit_loss_turns", attr(world, object, "credit_unprofitable_borrow_turns"))));
        auto recent = results ? results->recent(actor) : std::pair<bool, double>{false, 0};
        MarketOutlook outlook{false, false, 0};
        if (!world.flag(object, "is_government") && used >= int(max_unprofitable_borrow_turns) &&
            !(recent.first && recent.second > 1e-9))
            outlook = household_credit_outlook(world, banks, obligations, households, nutrition, work, actor, turn, food, sales);
        MarketCreditInputs assessment{banks.lending_capacity(bank), recent.second, outlook.value,
            banks.loan_rate(bank), used,
            int(max_unprofitable_borrow_turns), world.actors.alive[actor] != 0,
            world.flag(object, "business_closed"), world.flag(object, "is_government"), recent.first,
            outlook.available, outlook.known};
        auto limit = market_credit_limit(assessment);
        // Python represents unsupported/uncertain forecasts as None. Once the
        // consecutive-loss grace period is exhausted, None does not qualify
        // for more credit, but it does not abort the market turn.
        if (!limit.available) limit = {true, 0};
        double amount = banks.issue_loan(world, bank, object, requested, limit.amount, turn, region);
        if (amount > 0 && evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"bank_loan\",\"actor_id\":"
                                              << world.actors.ids[actor] << ",\"amount\":" << amount << "}\n";
        return amount;
    };
    auto fund = [&](Row actor, double target, std::string_view reason) {
        Row object = world.actors.objects[actor];
        double amount = std::min(banks.deposit_balance(bank, object), std::max(0.0, target - world.actors.cash[actor]));
        if (amount > 0) banks.withdraw(world, bank, object, amount, {region, turn, reason});
        borrow(actor, std::max(0.0, target - world.actors.cash[actor]));
    };
    for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i], object = world.actors.objects[actor];
        if (!world.actors.alive[actor] || world.flag(object, "military_unit_id")) continue;
        fund(actor, banks.loan_due(world, object), "scheduled_debt_service");
        double interest = 0;
        double repayment = banks.repay_loans(world, bank, object, &interest, region, turn);
        if (results) results->expense(actor, interest);
        if (repayment > 0 && evidence) *evidence << "{\"turn\":" << turn << ",\"kind\":\"bank_loan_repayment\",\"actor_id\":"
                                                 << world.actors.ids[actor] << ",\"amount\":" << repayment << "}\n";
        if (world.flag(object, "business_closed")) {
            world.set_attribute(object, "remainingCash", world.source.add_integer(0));
            continue;
        }
        bool company = world.flag(object, "is_corporation"), government = world.flag(object, "is_government");
        if (!company && !government) {
            auto meal = households.demand(world, nutrition, actor, 0);
            if (!meal.dependent_order)
                fund(actor, meal.meal_gap * std::max(0.0, food) * 1.75, "food_purchase_liquidity");
        }
        Row recipe = world.region_recipe(region, world.actor_output(actor));
        if (recipe != missing) {
            Row units = world.dictionary_find(recipe, "numInput");
            if (units != missing && world.source.numeric(units) > 0) {
                auto input = name_of(world, world.dictionary_find(recipe, "input"));
                fund(actor, price(world, region, input) * world.source.numeric(units), "production_input_liquidity");
            }
        }
        bool trader = world.flag(object, "is_trader");
        double multiplier = consumption.multiplier(actor), cash = world.actors.cash[actor];
        double deposits = banks.deposit_balance(bank, object);
        double fraction = trader ? .10 : std::clamp(.70 / std::max(1.0, multiplier), .30, .70);
        double floor = trader ? std::trunc(cost_of_living * 2) + std::trunc(goods * 15)
                              : std::trunc(goods * (100 / std::max(1.0, multiplier)));
        double excess = std::max(0.0, std::max(0.0, cash + deposits - floor) * fraction - deposits);
        if (cash > floor && excess > 0)
            banks.deposit(world, bank, object, std::min(cash - floor, excess), {region, turn, "excess_cash_sweep"});
        if (trader) {
            const uint32_t fg = uint32_t(world.commodity_id("food"));
            const double trader_food_inv = std::max(0.0, world.actors.inventory[world.actors.inventory_offsets[actor] + fg]);
            const double fprice = std::max(0.01, price(world, region, "food"));
            double reserve = std::max(0.0, 4.0 - trader_food_inv) * fprice;
            double liquid = world.actors.cash[actor] + banks.deposit_balance(bank, object);
            if (liquid < reserve) borrow(actor, reserve - liquid);
            const Row destination = world.actors.destination_regions[actor];
            if (destination != missing) {
                Row remote = world.regions.objects[destination], gov = world.field(world.field(remote, "_institutions"), "gov");
                double fee = .95;
                if (!world.source.is_null(gov)) {
                    if (world.flag(gov, "trader_recycling_enabled")) fee *= 1 - attr(world, gov, "trader_recycling_rate");
                    if (world.flag(gov, "import_tariff_enabled"))
                        fee *= 1 - attr(world, gov, "import_tariff_rate") * (1 - attr(world, gov, "import_drawback_rate"));
                }
                double fx_rate = 1.0;
                Row desks = world.attribute(world.regions.objects[region], "forex_desks");
                if (desks != missing && !world.source.is_null(desks)) {
                    Row desk = world.dictionary_find(desks, world.region_name(destination));
                    if (desk != missing && !world.source.is_null(desk)) {
                        desk = world.resolve(desk);
                        fx_rate = attr(world, desk, "mid", 1.0) * (1.0 - attr(world, desk, "spread", .02) / 2.0);
                    }
                }
                double cur_liquid = world.actors.cash[actor] + banks.deposit_balance(bank, object);
                std::vector<std::string_view> check_goods;
                if (world.actors.trade_good_present[actor]) {
                    auto tg_name = world.commodity_name(world.actors.trade_good_ids[actor]);
                    if (tg_name == "food" || tg_name == "wood" || tg_name == "furniture")
                        check_goods.push_back(tg_name);
                }
                for (auto g : {"food", "wood", "furniture"}) {
                    if (std::find(check_goods.begin(), check_goods.end(), g) == check_goods.end())
                        check_goods.push_back(g);
                }
                for (auto good : check_goods) {
                    double local = price(world, region, good);
                    if (local > 0 && price(world, destination, good) * fx_rate * fee > local * 1.05) {
                        Row rec = world.region_recipe(region, world.commodity_id(good));
                        Row mi = rec == missing ? missing : world.dictionary_find(rec, "maxinv");
                        double base_maxinv = (mi == missing || world.source.is_null(mi)) ? 10.0 : world.source.numeric(mi);
                        if (good == "wood") base_maxinv = std::max(base_maxinv, 25.0);
                        else if (good == "furniture") base_maxinv = std::max(base_maxinv, 12.0);
                        int cap_mult = std::clamp(1 + int(std::floor(std::max(0.0, cur_liquid) / std::max(20.0, 5.0 * local))), 1, 5);
                        double target = local * (base_maxinv * cap_mult) + reserve;
                        double available = world.actors.cash[actor] + banks.deposit_balance(bank, object);
                        if (available < target) borrow(actor, target - available);
                        break;
                    }
                }
            }
        }
        world.set_attribute(object, "remainingCash", world.source.add_number(world.actors.cash[actor]));
    }
}
}
