#include "core_loop.hpp"
#include "corporate_governance.hpp"
#include "frontier_claims.hpp"
#include "market_finance.hpp"
#include "market_concessions.hpp"
#include "market_journal.hpp"
#include "local_goods_market.hpp"
#include "market_metrics.hpp"
#include "economic_ledger.hpp"
#include "production.hpp"
#include "machinery_depreciation.hpp"
#include "trader_lifecycle.hpp"
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace coc {
namespace {
void assess_fixed_cash_tax(World& world, CashObligations& obligations, RegionRow region,
                           uint64_t turn, RecordWriter& evidence) {
    if (!world.taxation_enabled) return;
    const Row tile = world.region_node(region).raw();
    Row amount_cell = world.attribute(tile, "cash_tax_per_person");
    const double amount = amount_cell == missing || world.source.is_null(amount_cell)
        ? 0 : std::max(0.0, world.source.numeric(amount_cell));
    if (amount <= 0) return;
    Row government = world.field(world.field(tile, "_institutions"), "gov");
    if (government == missing || world.source.is_null(government)) return;
    Row agent = world.field(world.resolve(government), "agent");
    if (agent == missing || world.source.is_null(agent)) return;
    const ActorRow creditor(world.actor_row(world.resolve(agent)));
    if (!creditor) return;
    const RowRange range = world.region_actor_range(region);
    std::vector<ActorRow> actors;
    actors.reserve(range.size());
    for (uint32_t position = range.begin; position < range.end; ++position)
        actors.emplace_back(world.regions.actor_roster[position]);
    std::sort(actors.begin(), actors.end(), [&](ActorRow left, ActorRow right) {
        return world.actors.ids[left.raw()] < world.actors.ids[right.raw()];
    });
    for (ActorRow actor : actors) {
        const Row slot = actor.raw();
        const Row object = world.actor_node(actor).raw();
        if (!world.actors.alive[slot] || world.flag(object, "is_trader") ||
                world.flag(object, "is_government") || world.flag(object, "is_corporation") ||
                world.flag(object, "is_lord") || world.flag(object, "military_unit_id")) continue;
        if (world.has_actor_role(slot, NativeChildRole) &&
                double(turn) - world.actors.birth_round[slot] < 14.0) continue;
        obligations.assess(world, region.raw(), world.actors.ids[slot], world.actors.ids[creditor.raw()],
                           "cash_tax", amount, turn, 0, std::nullopt, &evidence);
    }
}

}

double CoreLoop::buy_public_food(Row region, double price, const FarmMarketView& market_farms,
                                const std::vector<int64_t>& seller_asks, RecordWriter& evidence) {
    constexpr double desired = 16;
    const uint64_t turn = world.turn;
    Row first_actor = world.regions.actor_offsets[region];
    Row end_actor = world.regions.actor_offsets[region + 1];
    Row bank = world.regions.banks[region];
    std::vector<Row> sellers(order.rows.begin() + first_actor, order.rows.begin() + end_actor);
    double total = 0;
    for (bool charity : {true, false}) {
        bool emergency = !charity && institutions.emergency_policy(region);
        if (emergency) {
            std::stable_sort(sellers.begin(), sellers.end(), [&](Row a, Row b) {
                double left = public_food_surplus(world, households, nutrition, market_farms, a, true);
                double right = public_food_surplus(world, households, nutrition, market_farms, b, true);
                return left != right ? left > right : world.actors.ids[a] < world.actors.ids[b];
            });
            institutions.prepare_emergency_meal_target(world, nutrition, region);
        } else {
            std::stable_sort(sellers.begin(), sellers.end(), [&](Row a, Row b) {
                return seller_asks[order.position(a) - first_actor]
                     > seller_asks[order.position(b) - first_actor];
            });
        }
        if (auto bid = institutions.food_market_order(world, banks, region, desired, price, charity, turn)) {
            double remaining = bid->quantity;
            double cash = std::min(banks.liquid_cash(world, bank, bid->object),
                                   std::max(0.0, funds.cash(bid->account)));
            for (Row seller : sellers) {
                if (remaining <= 0 || cash < price) break;
                double available = public_food_surplus(world, households, nutrition, market_farms, seller, emergency);
                double bought = std::min({remaining, available, std::floor(cash / price)});
                if (bought <= 0) continue;
                double receipt = bought * price;
                institutions.settle_food_purchase(world, region, *bid, seller, bought, price);
                market_results.public_income(seller, receipt);
                record_public_food_sale(world, turn, seller, charity ? std::nullopt : std::optional{bid->buyer_id},
                                        food_name, bought, price, false);
                cash -= receipt;
                remaining -= bought;
                total += bought;
                evidence << "{\"turn\":" << turn << ",\"kind\":\"public_food_purchase\",\"region\":"
                         << region << ",\"buyer_id\":" << bid->buyer_id << ",\"seller_id\":"
                         << world.actors.ids[seller] << ",\"quantity\":" << bought
                         << ",\"unit_price\":" << price << ",\"paid\":" << receipt << "}\n";
            }
        }
        institutions.deposit_market_cash(world, banks, region, charity, turn);
    }
    return total;
}

CoreLoop::CoreLoop(World& state, bool market_preview) : world(state), random(world), cache(world, random),
    opening(world), nutrition(world), consumption(world), order(world), schedule(world),
    funds(world), banks(world, funds), obligations(world), institutions(world, funds), water(world), farms(world), crops(world), households(world), wealth(world, banks),
    reproduction(world, random, cache, nutrition, funds, banks, wealth),
    mortality(world, cache, nutrition, banks, wealth, institutions), charity(world, schedule), occupation(world),
    social(world), histories(world, schedule), closeout(world, schedule), work(world),
    migration(world, banks, order, households), actor_trace(world), market_results(world), market_sales(world),
    trade_market_sales(world),
    meal_market_preview(market_preview), household_lifecycle_enabled(world.household_lifecycle_enabled) {
    if (meal_market_preview) {
        Row goods = world.source.field(world.source.root, "goods");
        for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
            Row item = world.source.child(goods, i);
            Row name = world.source.field(item, "name");
            if (world.source.string(name) == "food") {
                food_good = world.source.integer(world.source.field(item, "value"));
                food_name = name;
            }
        }
        if (food_good == UINT32_MAX) throw std::runtime_error("Missing market food commodity");
    }
    if (world.turn > uint64_t(INT64_MAX)) throw std::runtime_error("Native turn exceeds supported signed clock");
    // Rebuilt engines must save the climate state for the current world turn,
    // not Opening's default turn zero.
    opening.advance(world, world.turn);
    Row previous = world.source.find(world.source.root, "native_execution");
    if (previous != missing && world.source.integer(world.source.field(previous, "version")) != 1)
        throw std::runtime_error("Unsupported native execution-cache version");
    if (previous == missing) previous = world.source.find(world.source.root, "native_core_preview");
    if (previous != missing) {
        Row values = world.source.find(previous, "wealth_cache_by_id");
        if (values == missing) throw std::runtime_error("Unsupported prototype wealth-cache layout");
        std::unordered_map<uint64_t, Row> rows;
        for (Row row = 0; row < world.actors.ids.size(); ++row) rows.emplace(world.actors.ids[row], row);
        std::vector<bool> assigned(rows.size());
        for (Row i = 0; i < world.source.nodes[values].count; ++i) {
            Row entry = world.source.child(values, i);
            auto found = rows.find(world.source.integer(world.source.child(entry, 0)));
            if (found == rows.end()) continue; // Removed actors leave probate references behind.
            if (assigned[found->second]) throw std::runtime_error("Duplicate wealth-cache actor identity");
            Row value = world.source.child(entry, 1);
            wealth.cached[found->second] = world.source.is_null(value) ? std::numeric_limits<double>::quiet_NaN() : world.source.numeric(value);
            assigned[found->second] = true;
        }
    }
    // Lifecycle estate settlement must reclaim cargo already on routes even
    // when no trading gate is active this turn. Construct the route index for
    // that cleanup, while keeping route advancement/export execution gated.
    if (world.regional_trade_enabled || world.local_market_enabled
            || world.household_lifecycle_enabled) {
        try { trade_routes = std::make_unique<TradeRoutes>(world, funds, institutions, order); }
        catch (const std::exception& error) {
            throw std::runtime_error("Native route setup failed: " + std::string(error.what()));
        }
    }
    if (world.forex_enabled) forex_cycle = std::make_unique<ForexCycle>(world, order);
    for (uint8_t wilderness : world.regions.wilderness) settled.push_back(!wilderness);
    for (const auto& group : schedule.groups) if (group.provincial)
        for (Row region : group.regions)
            if (!world.regions.wilderness[region]) settled[region] = true;
    for (Row actor : world.actors.objects) update_multiplier.push_back(world.flag(actor, "alive") && !world.flag(actor, "is_corporation"));
    group_members.reserve(world.actors.ids.size());
    actor_append_hooks = {
        [this](Row actor) {
            const Row bank = world.regions.banks[world.actors.regions[actor]];
            if (bank != missing) banks.relocate_member(actor, missing, bank);
        },
        [this](Row actor) { funds.append_actor(actor); },
        [this](Row actor) { consumption.append_actor(world, actor); },
        [this](Row actor) { households.append_actor(world, actor); },
        [this](Row actor) { nutrition.append_actor(world, actor); },
        [this](Row actor) { occupation.append_actor(world, actor); },
        [this](Row actor) { opening.append_actor(world, actor); },
        [this](Row actor) { histories.append_actor(world, actor); },
        [this](Row actor) { wealth.append_actor(world, actor); },
        [this](Row actor) { work.append_actor(world, actor); },
        [this](Row actor) { market_results.append_actor(world, actor); },
        [this](Row actor) { actor_trace.append_actor(actor); },
        [this](Row actor) { crops.append_actor(world, actor); },
        [this](Row actor) { if (forex_cycle) forex_cycle->append_actor(actor); },
    };
}
void CoreLoop::step_opening(uint64_t turn, std::unique_ptr<FarmMarketView>& market_farms) {
    opening.begin_turn(world, &settled);
    for (Row region = 0; region < world.regions.objects.size(); ++region) {
        world.set_attribute(world.regions.objects[region], "labor_scheduler_last_turn",
                            world.source.add_integer(int64_t(turn)));
    }
    institutions.begin_turn();
    world.reset_actor_food_levies();
    if (meal_market_preview) market_results.begin();
    if (world.regional_trade_enabled && trade_routes) trade_routes->open_turn();
    water.allocate(turn);
    farms.settle_succession(world, order, turn);
    households.prepare(world, turn);
    farms.initialize(world, turn, water);
    farms.save(world);
    // Seeded opening farms must be indexed before ensure_operations checks for
    // existing operators; otherwise its zero-stock records can overwrite them.
    farms.ensure_operations(world, turn);
    // Python prepares food endowments and opens farm operations before
    // scheduled arrivals, then rebuilds households before regional work.
    // Arriving first here changed the source tile's opening farm roster.
    migration.arrive(turn);
    if (meal_market_preview || institutions.any_emergency_policy()) {
        market_farms = std::make_unique<FarmMarketView>(world, farms, turn);
    }
    if (meal_market_preview) {
        world.reset_actor_food_purchased();
    }
    opening.advance(world, turn);
    actor_trace.begin(world, banks, nutrition, turn);
    nutrition.begin_records();
    institutions.flows.clear();
}

void CoreLoop::pay_deposit_interest(Row region, uint64_t turn, RecordWriter& evidence) {
    for (const auto& payment : banks.pay_interest(world, world.regions.banks[region], group_members,
                                                  {region, turn, {}}))
        evidence << "{\"turn\":" << turn << ",\"kind\":\"deposit_interest\",\"actor_id\":" << payment.actor_id
                 << ",\"amount\":" << payment.amount << "}\n";
}

void CoreLoop::step_wilderness_region(Row region, uint64_t turn, bool rng_audit, RecordWriter& evidence) {
    if (world.wilderness_enabled) households.rebuild(world, region, turn);
    double food_foraged = 0;
    if (world.foraging_enabled) {
        work.prepare(world, funds, nutrition, occupation, order, region, turn, &banks);
        food_foraged = foraging.gather_region(world, nutrition, households, work, crops,
                                              region, turn, evidence);
    }
    const Row begin = world.regions.actor_offsets[region];
    const Row end = world.regions.actor_offsets[region + 1];
    if (world.wilderness_enabled) {
        histories.begin_population_sample(world, order, region);
        if (world.household_food_enabled) households.allocate(world, nutrition, region);
        for (Row position = begin; position < end; ++position) {
            const Row actor = order.rows[position];
            const Row object = world.actors.objects[actor];
            if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
                    || world.has_actor_role(actor, GovernmentRole)
                    || world.flag(object, "military_unit_id")) continue;
            if (const Meal* meal = nutrition.consume_person(world, actor, turn))
                evidence << "{\"turn\":" << turn << ",\"kind\":\"meal\",\"actor_id\":"
                         << meal->actor_id << ",\"eaten\":" << meal->eaten
                         << ",\"deficit_after\":" << meal->deficit_after << "}\n";
        }
        if (household_lifecycle_enabled) {
            const double capacity = world.regions.max_agents_present[region]
                ? world.regions.max_agents[region] : 400;
            for (Row position = begin; position < end; ++position) {
                const Row actor = order.rows[position];
                const Row object = world.actors.objects[actor];
                if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)
                        || world.has_actor_role(actor, GovernmentRole)
                        || world.flag(object, "military_unit_id")) continue;
                bool starved = false;
                double inheritance_income = 0;
                if (mortality.attempt(region, actor, turn, opening.costs[region], end - begin,
                                      capacity, &starved, &inheritance_income,
                                      trade_routes.get(), rng_audit, &evidence)) {
                    histories.record_death(region, starved, mortality.last_death_was_disease());
                    closeout.record_inheritance(region, inheritance_income);
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"death\",\"actor_id\":"
                             << world.actors.ids[actor] << "}\n";
                }
            }
        }
    }
    histories.sample(world, nutrition, banks, order, opening, social, region, turn);
    histories.set_food_foraged(world, region, food_foraged);
}

void CoreLoop::pay_parental_leave(Row region, uint64_t turn, RecordWriter& evidence) {
    Row institutions_row = world.field(world.regions.objects[region], "_institutions");
    Row local_government = world.field(institutions_row, "gov");
    if (local_government != missing && !world.source.is_null(local_government))
        local_government = world.resolve(local_government);
    for (auto i = world.regions.actor_offsets[region];
         i < world.regions.actor_offsets[region + 1]; ++i) {
        Row actor = order.rows[i];
        if (!world.actors.alive[actor] || world.has_actor_role(actor, CorporationRole)) continue;
        Row person = world.actors.objects[actor];
        Row remaining_value = world.attribute(person, "_parental_leave_turns_remaining");
        if (remaining_value == missing || world.source.is_null(remaining_value)
                || world.source.numeric(remaining_value) <= 0) continue;
        Row government = world.government_for_actor(person);
        if (government == missing || world.source.is_null(government))
            government = local_government;
        else government = world.resolve(government);
        if (government == missing || world.source.is_null(government)
                || !world.flag(government, "parental_leave_enabled")) continue;
        Row government_agent = world.resolve(world.field(government, "agent"));
        Row government_account = funds.bind(government_agent);
        Row scheduled_value = world.attribute(government, "parental_leave_amount_per_turn");
        const double scheduled = scheduled_value == missing || world.source.is_null(scheduled_value)
            ? 0.0 : std::max(0.0, world.source.numeric(scheduled_value));
        const double paid = std::min(scheduled, std::max(0.0, funds.cash(government_account)));
        if (paid > 0) {
            funds.change(government_account, -paid);
            funds.change(funds.bind(person), paid);
            Row detail = economic_event_detail(world, {
                {"scheduled_per_turn", world.source.add_number(scheduled)},
                {"government", world.field(government, "name")}});
            record_cash_transfer_event(world,
                world.regions.objects[region], "parental_leave", turn,
                uint64_t(world.source.integer(world.field(government_agent, "id"))),
                world.actors.ids[actor], paid, detail);
        }
        world.set_attribute(person, "_parental_leave_turns_remaining",
            world.source.add_integer(int64_t(world.source.numeric(remaining_value) - 1)));
        evidence << "{\"turn\":" << turn << ",\"kind\":\"parental_leave\",\"actor_id\":"
                 << world.actors.ids[actor] << ",\"amount\":" << paid << "}\n";
    }
}

void CoreLoop::step_agricultural_policy(Row region, uint64_t turn, RecordWriter& evidence) {
    Row tile = world.regions.objects[region];
    if (!world.flag(tile, "era1_2_tech_enabled")) return;
    Row inst = world.field(tile, "_institutions");
    Row gov = (inst != missing && !world.source.is_null(inst)) ? world.field(inst, "gov") : missing;
    if (gov == missing || world.source.is_null(gov)) return;
    Row gov_agent = world.resolve(world.field(world.resolve(gov), "agent"));
    if (gov_agent == missing || world.source.is_null(gov_agent)) return;

    auto attr_num = [&](Row obj, std::string_view key, double def = 0.0) -> double {
        Row v = world.attribute(obj, key);
        return (v == missing || world.source.is_null(v)) ? def : world.source.numeric(v);
    };
    const uint32_t wood_id = world.commodity_id("wood");
    Row food_rec = world.region_recipe(region, food_good);
    Row fp_n = food_rec != missing ? world.dictionary_find(food_rec, "price") : missing;
    const double fp = (fp_n != missing && !world.source.is_null(fp_n)) ? std::max(0.01, world.source.numeric(fp_n)) : 1.0;
    Row wood_rec = wood_id != missing ? world.region_recipe(region, wood_id) : missing;
    Row wp_n = wood_rec != missing ? world.dictionary_find(wood_rec, "price") : missing;
    const double wp = (wp_n != missing && !world.source.is_null(wp_n)) ? std::max(0.01, world.source.numeric(wp_n)) : 1.0;

    const Row bank = world.regions.banks[region];
    const Row begin = world.regions.actor_offsets[region];
    const Row end = world.regions.actor_offsets[region + 1];
    size_t living_pop = 0;
    double corp_wage_sum = 0.0;
    size_t corp_wage_cnt = 0;
    bool any_hungry = false;
    for (Row pos = begin; pos < end; ++pos) {
        Row a = world.regions.actor_roster[pos];
        if (!world.actors.alive[a]) continue;
        if (world.has_actor_role(a, CorporationRole)) {
            if (!world.actors.business_closed[a]) {
                const double w = world.actor_wage(a, 0.0);
                if (w > 0.0) { corp_wage_sum += w; ++corp_wage_cnt; }
            }
            continue;
        }
        if (world.has_actor_role(a, GovernmentRole)) continue;
        ++living_pop;
        if (world.actors.hungry_steps[a] > 0) any_hungry = true;
    }
    if (living_pop == 0) return;

    const double cpi = world.region_cpi(region);
    const double col_turn = std::max(cpi, opening.costs[region] / 5.0);
    const double avg_corp_w = corp_wage_cnt > 0 ? (corp_wage_sum / double(corp_wage_cnt)) : col_turn;
    const double construction_wage = std::max({cpi, 1.1 * col_turn, avg_corp_w});
    Row gov_acct = funds.bind(gov_agent);

    double project_borrowed = attr_num(tile, "_granary_project_borrowed", 0.0);
    const double project_borrow_cap = attr_num(tile, "_granary_project_borrow_cap", 0.0);

    auto gov_pay = [&](Row recipient_obj, double amount, const char* withdraw_reason, bool allow_borrow) -> double {
        if (amount <= 0.0) return 0.0;
        const double buffer = 5.0 * cpi;
        double avail = std::max(0.0, funds.cash(gov_acct) - buffer);
        if (avail < amount && bank != missing && !banks.is_frozen(bank)) {
            const double dep = std::min(banks.accessible_deposits(bank, gov_agent), amount - avail);
            if (dep > 0.0) banks.withdraw(world, bank, gov_agent, dep, {region, turn, withdraw_reason});
            avail = std::max(0.0, funds.cash(gov_acct) - buffer);
        }
        if (allow_borrow && avail + 1e-9 < amount && bank != missing && !banks.is_frozen(bank)
                && banks.lending_capacity(bank) > 0.0 && project_borrowed < project_borrow_cap) {
            const double need = amount - avail;
            const double headroom = std::max(0.0, project_borrow_cap - project_borrowed);
            const double allowed = std::min({need, headroom, banks.lending_capacity(bank)});
            if (allowed > 0.0) {
                banks.issue_loan(world, bank, gov_agent, allowed, allowed, turn, region);
                project_borrowed += allowed;
                world.set_attribute(tile, "_granary_project_borrowed", world.source.add_number(project_borrowed));
            }
            avail = std::max(0.0, funds.cash(gov_acct) - buffer);
        }
        const double paid = std::min(amount, avail);
        if (paid > 0.0) {
            funds.change(gov_acct, -paid);
            funds.change(funds.bind(recipient_obj), paid);
        }
        return paid;
    };

    // 1. Progress active public granary construction (wood procurement + labor hiring, hungry/poorest first)
    if (world.flag(tile, "_granary_project_active")) {
        double wood_needed = attr_num(tile, "_granary_wood_needed", 20.0);
        double wood_procured = attr_num(tile, "_granary_wood_procured", 0.0);
        double labor_days = attr_num(tile, "_granary_labor_days", 10.0);
        double labor_done = attr_num(tile, "_granary_labor_done", 0.0);

        if (wood_id != missing && wood_procured + 1e-6 < wood_needed) {
            double to_buy = std::min(wood_needed - wood_procured, std::max(5.0, std::ceil(wood_needed / 4.0)));
            for (Row pos = begin; pos < end && to_buy > 1e-6; ++pos) {
                Row a = world.regions.actor_roster[pos];
                if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                        || world.has_actor_role(a, TraderRole)) continue;
                const Row ibeg = world.actors.inventory_offsets[a];
                const Row iend = world.actors.inventory_offsets[a + 1];
                if (wood_id >= iend - ibeg) continue;
                const double seller_wood = world.actors.inventory[ibeg + wood_id];
                if (seller_wood < 1.0) continue;
                const double qty = std::min(to_buy, std::floor(seller_wood));
                if (qty < 1.0) continue;
                const double cost = std::round(qty * wp * 100.0) / 100.0;
                const double paid = gov_pay(world.actors.objects[a], cost, "granary_wood_purchase", true);
                if (paid + 1e-6 >= cost) {
                    world.actors.inventory[ibeg + wood_id] -= qty;
                    world.set_actor_inventory_graph_number(a, wood_id, world.actors.inventory[ibeg + wood_id]);
                    wood_procured += qty;
                    to_buy -= qty;
                } else if (paid > 0.0) {
                    const double actual_qty = std::min(qty, paid / std::max(0.01, wp));
                    world.actors.inventory[ibeg + wood_id] -= actual_qty;
                    world.set_actor_inventory_graph_number(a, wood_id, world.actors.inventory[ibeg + wood_id]);
                    wood_procured += actual_qty;
                    break;
                } else {
                    break;
                }
            }
            world.set_attribute(tile, "_granary_wood_procured", world.source.add_number(wood_procured));
        }

        if (wood_procured >= 0.25 * wood_needed && labor_done + 1e-6 < labor_days) {
            std::vector<Row> candidates;
            for (Row pos = begin; pos < end; ++pos) {
                Row a = world.regions.actor_roster[pos];
                if (!world.actors.alive[a] || world.has_actor_role(a, CorporationRole)
                        || world.has_actor_role(a, GovernmentRole) || world.has_actor_role(a, TraderRole)
                        || world.has_actor_role(a, LordRole) || world.actors.employers[a] != missing) continue;
                Row obj = world.actors.objects[a];
                if (world.flag(obj, "military_unit_id")) continue;
                const double age = double(turn) - world.actors.birth_round[a];
                if (world.has_actor_role(a, NativeChildRole) && age < 16.0) continue;
                candidates.push_back(a);
            }
            // Prioritize hungry workers first, then poorest cash balance (public-works relief)
            std::sort(candidates.begin(), candidates.end(), [&](Row a, Row b) {
                if (world.actors.hungry_steps[a] != world.actors.hungry_steps[b])
                    return world.actors.hungry_steps[a] > world.actors.hungry_steps[b];
                if (world.actors.cash[a] != world.actors.cash[b])
                    return world.actors.cash[a] < world.actors.cash[b];
                return world.actors.ids[a] < world.actors.ids[b];
            });
            const size_t max_hire = size_t(std::min(labor_days - labor_done, std::max(2.0, std::ceil(labor_days / 6.0))));
            size_t hired = 0;
            for (Row w : candidates) {
                if (hired >= max_hire) break;
                const double paid = gov_pay(world.actors.objects[w], construction_wage, "granary_construction_wage", true);
                if (paid + 1e-6 < construction_wage * 0.5) break;
                labor_done += 1.0;
                ++hired;
            }
            world.set_attribute(tile, "_granary_labor_done", world.source.add_number(labor_done));
        }

        if (wood_procured + 1e-6 >= wood_needed && labor_done + 1e-6 >= labor_days) {
            const double target_cap = attr_num(tile, "_granary_target_cap", 15.0 * double(living_pop));
            const double new_cap = attr_num(tile, "_granary_capacity", 0.0) + target_cap;
            world.set_attribute(tile, "_granary_capacity", world.source.add_number(new_cap));
            world.set_attribute(tile, "_granary_project_active", world.source.add_boolean(false));
            evidence << "{\"turn\":" << turn << ",\"kind\":\"granary_completed\",\"region\":" << region
                     << ",\"capacity\":" << new_cap << ",\"wood\":" << wood_procured
                     << ",\"labor_days\":" << labor_done << "}\n";
        }
    }

    // 2. Public granary 1%/turn spoilage & AAA <-> Ever-Normal Granary Handoff
    double granary_cap = attr_num(tile, "_granary_capacity", 0.0);
    double granary_stock = attr_num(tile, "_granary_stock", 0.0);
    if (granary_stock > 0.0) {
        granary_stock *= 0.99;
        if (granary_stock < 0.01) granary_stock = 0.0;
    }

    const double support_floor = 0.35;
    const double release_ceiling = 2.00;
    double aaa_recent = attr_num(tile, "_aaa_recent_count", 0.0);
    const double aaa_last = attr_num(tile, "_aaa_last_turn", -100.0);
    if (double(turn) - aaa_last > 10.0) aaa_recent = 0.0;

    if (fp < support_floor) {
        // Ongoing price-support funded strictly from tax cash/deposits (no borrowing), capped at 15%/turn
        const double gov_liquid = std::max(0.0, funds.cash(gov_acct) - 5.0 * cpi)
            + (bank != missing && !banks.is_frozen(bank) ? banks.accessible_deposits(bank, gov_agent) : 0.0);
        double support_budget = gov_liquid * 0.15;
        double bought_total = 0.0;
        double aaa_disposed = 0.0;
        for (Row pos = begin; pos < end && support_budget > 0.05; ++pos) {
            Row a = world.regions.actor_roster[pos];
            if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                    || world.has_actor_role(a, TraderRole) || world.actors.outputs[a] != food_good) continue;
            const Row ibeg = world.actors.inventory_offsets[a];
            const Row iend = world.actors.inventory_offsets[a + 1];
            if (food_good >= iend - ibeg) continue;
            double stock = world.actors.inventory[ibeg + food_good];
            if (granary_cap > 0.0 && granary_stock + 1.0 < granary_cap && stock > 18.0 && support_budget > 0.05) {
                // Ever-Normal Granary buffer-stock purchase at support_floor
                const double free_space = granary_cap - granary_stock;
                const double qty = std::min({stock - 18.0, free_space, support_budget / support_floor});
                const double cost = std::round(qty * support_floor * 100.0) / 100.0;
                const double paid = gov_pay(world.actors.objects[a], cost, "granary_food_purchase", false);
                if (paid > 0.0) {
                    const double actual_qty = std::min(qty, paid / support_floor);
                    stock -= actual_qty;
                    world.actors.inventory[ibeg + food_good] = stock;
                    world.set_actor_inventory_graph_number(a, food_good, stock);
                    granary_stock += actual_qty;
                    bought_total += actual_qty;
                    support_budget = std::max(0.0, support_budget - paid);
                }
            }
            // New Deal AAA disposal stipend if no granary yet OR granary is full
            if ((granary_cap <= 0.0 || granary_stock + 1.0 >= granary_cap) && stock > 24.0 && support_budget > 0.05) {
                const double excess = std::min(stock - 24.0, support_budget / (0.60 * support_floor));
                const double stipend = std::round(excess * 0.60 * support_floor * 100.0) / 100.0;
                const double paid = gov_pay(world.actors.objects[a], stipend, "aaa_surplus_stipend", false);
                if (paid > 0.0) {
                    const double disposed = std::min(excess, paid / (0.60 * support_floor));
                    stock -= disposed;
                    world.actors.inventory[ibeg + food_good] = stock;
                    world.set_actor_inventory_graph_number(a, food_good, stock);
                    aaa_disposed += disposed;
                    support_budget = std::max(0.0, support_budget - paid);
                }
            }
        }
        if (aaa_disposed > 0.0) {
            aaa_recent = std::min(10.0, aaa_recent + 1.0);
            world.set_attribute(tile, "_aaa_recent_count", world.source.add_number(aaa_recent));
            world.set_attribute(tile, "_aaa_last_turn", world.source.add_number(double(turn)));
            evidence << "{\"turn\":" << turn << ",\"kind\":\"aaa_surplus_disposal\",\"region\":" << region
                     << ",\"units\":" << aaa_disposed << ",\"food_price\":" << fp << "}\n";
        }
        if (bought_total > 0.0) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\"granary_purchase\",\"region\":" << region
                     << ",\"units\":" << bought_total << ",\"stock\":" << granary_stock
                     << ",\"capacity\":" << granary_cap << "}\n";
        }
    } else if ((fp > release_ceiling || any_hungry) && granary_stock > 0.5) {
        double release_budget = std::min(granary_stock, std::max(5.0, granary_stock * 0.25));
        double released_free = 0.0, released_sold = 0.0;
        const double sale_price = std::min(fp, release_ceiling);
        for (Row pos = begin; pos < end && release_budget > 0.5; ++pos) {
            Row a = world.regions.actor_roster[pos];
            if (!world.actors.alive[a] || world.has_actor_role(a, CorporationRole)
                    || world.has_actor_role(a, GovernmentRole)) continue;
            const Row ibeg = world.actors.inventory_offsets[a];
            const Row iend = world.actors.inventory_offsets[a + 1];
            if (food_good >= iend - ibeg) continue;
            if (world.actors.hungry_steps[a] > 0) {
                const double ration = std::min(2.0, release_budget);
                world.actors.inventory[ibeg + food_good] += ration;
                world.set_actor_inventory_graph_number(a, food_good, world.actors.inventory[ibeg + food_good]);
                granary_stock -= ration;
                release_budget -= ration;
                released_free += ration;
            }
        }
        if (fp > release_ceiling && release_budget > 0.5) {
            for (Row pos = begin; pos < end && release_budget > 0.5; ++pos) {
                Row a = world.regions.actor_roster[pos];
                if (!world.actors.alive[a] || world.has_actor_role(a, CorporationRole)
                        || world.has_actor_role(a, GovernmentRole)) continue;
                const Row ibeg = world.actors.inventory_offsets[a];
                const Row iend = world.actors.inventory_offsets[a + 1];
                if (food_good >= iend - ibeg) continue;
                const double cur_f = world.actors.inventory[ibeg + food_good];
                if (cur_f >= 6.0 || world.actors.cash[a] < sale_price) continue;
                const double want = std::min({6.0 - cur_f, release_budget, std::floor(world.actors.cash[a] / sale_price)});
                if (want < 1.0) continue;
                const double cost = std::round(want * sale_price * 100.0) / 100.0;
                if (world.actors.cash[a] + 1e-9 >= cost) {
                    funds.change(funds.bind(world.actors.objects[a]), -cost);
                    funds.change(gov_acct, cost);
                    world.actors.inventory[ibeg + food_good] += want;
                    world.set_actor_inventory_graph_number(a, food_good, world.actors.inventory[ibeg + food_good]);
                    granary_stock -= want;
                    release_budget -= want;
                    released_sold += want;
                }
            }
        }
        if (released_free > 0.0 || released_sold > 0.0) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\"granary_release\",\"region\":" << region
                     << ",\"free_rations\":" << released_free << ",\"sold_units\":" << released_sold
                     << ",\"stock_after\":" << granary_stock << "}\n";
        }
    }
    world.set_attribute(tile, "_granary_stock", world.source.add_number(granary_stock));

    // 3. Decide whether to start or expand a public granary (every 5 turns, capped at 15x living_pop)
    if (turn > 0 && turn % 5 == 0 && !world.flag(tile, "_granary_project_active")
            && granary_cap < 15.0 * double(living_pop)) {
        const bool trigger_aaa = (aaa_recent >= 3.0);
        const bool trigger_famine = (fp > 2.5 || any_hungry) && (granary_cap < 10.0 * double(living_pop));
        if (trigger_aaa || trigger_famine) {
            const double wood_needed = std::max(20.0, std::ceil(0.25 * double(living_pop)));
            const double labor_days = std::max(10.0, std::ceil(0.15 * double(living_pop)));
            const double est_cost = wood_needed * wp + labor_days * construction_wage;
            const double gov_liquid = std::max(0.0, funds.cash(gov_acct))
                + (bank != missing && !banks.is_frozen(bank) ? banks.accessible_deposits(bank, gov_agent) : 0.0);
            const double max_loan = std::min(est_cost * 0.80, std::max(100.0 * cpi, gov_liquid * 1.5));
            const double borrow_cap = (bank != missing && !banks.is_frozen(bank))
                ? std::min(max_loan, banks.lending_capacity(bank)) : 0.0;
            if (gov_liquid + borrow_cap >= 1.15 * est_cost) {
                const double target_cap = std::max(100.0, 15.0 * double(living_pop) - granary_cap);
                world.set_attribute(tile, "_granary_project_active", world.source.add_boolean(true));
                world.set_attribute(tile, "_granary_wood_needed", world.source.add_number(wood_needed));
                world.set_attribute(tile, "_granary_wood_procured", world.source.add_number(0.0));
                world.set_attribute(tile, "_granary_labor_days", world.source.add_number(labor_days));
                world.set_attribute(tile, "_granary_labor_done", world.source.add_number(0.0));
                world.set_attribute(tile, "_granary_target_cap", world.source.add_number(target_cap));
                world.set_attribute(tile, "_granary_project_borrowed", world.source.add_number(0.0));
                world.set_attribute(tile, "_granary_project_borrow_cap", world.source.add_number(borrow_cap));
                evidence << "{\"turn\":" << turn << ",\"kind\":\"granary_project_started\",\"region\":" << region
                         << ",\"wood_needed\":" << wood_needed << ",\"labor_days\":" << labor_days
                         << ",\"est_cost\":" << est_cost << ",\"borrow_cap\":" << borrow_cap
                         << ",\"trigger\":\"" << (trigger_aaa ? "aaa_drain" : "famine_risk") << "\"}\n";
            }
        }
    }
}

size_t CoreLoop::step_region_demographics(Row region, uint64_t turn, bool rng_audit, RecordWriter& evidence) {
    const uint64_t shuffle_words_before = random.words_used;
    const uint64_t shuffle_state_before = rng_audit ? random.state_signature() : 0;
    order.shuffle_region(world, region, random);
    // Python refills rand immediately after its raw resident shuffle.
    cache.reset();
    if (rng_audit) {
        uint64_t actor_hash = 14695981039346656037ULL;
        std::vector<uint64_t> shuffled_actor_ids;
        for (auto position = world.regions.actor_offsets[region];
             position < world.regions.actor_offsets[region + 1]; ++position) {
            const uint64_t id = world.actors.ids[order.rows[position]];
            shuffled_actor_ids.push_back(id);
            for (unsigned shift = 0; shift < 64; shift += 8) {
                actor_hash ^= (id >> shift) & 0xff;
                actor_hash *= 1099511628211ULL;
            }
        }
        evidence << "{\"turn\":" << turn << ",\"kind\":\"rng_shuffle_audit\",\"region\":\""
                 << world.regions.names[region] << "\",\"words_before\":" << shuffle_words_before
                 << ",\"state_before\":\"" << std::to_string(shuffle_state_before)
                 << "\",\"words_after\":" << random.words_used << ",\"state_after\":\""
                 << std::to_string(random.state_signature()) << "\",\"actor_hash\":\""
                 << std::to_string(actor_hash) << "\",\"actor_ids\":[";
        for (size_t i = 0; i < shuffled_actor_ids.size(); ++i) {
            if (i) evidence << ',';
            evidence << shuffled_actor_ids[i];
        }
        evidence << "]}\n";
    }
    auto begin = world.regions.actor_offsets[region];
    auto end = world.regions.actor_offsets[region + 1];
    histories.begin_population_sample(world, order, region);
    size_t next_agents_count = 0;
    for (auto i = begin; i < end; ++i) {
        Row actor = order.rows[i];
        if (!world.actors.alive[actor]) continue;
        Row object = world.actors.objects[actor];
        if (world.flag(object, "is_corporation") || world.flag(object, "is_government")
                || world.flag(object, "military_unit_id")) {
            ++next_agents_count;
            continue;
        }
        for (const auto& use : consumption.consume_nonfood(world, actor, cache)) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\"nonfood\",\"actor_id\":" << use.actor
                     << ",\"good\":" << use.good << ",\"before\":" << use.before << ",\"after\":" << use.after << "}\n";
        }
        if (const Meal* meal = nutrition.consume_person(world, actor, turn))
            evidence << "{\"turn\":" << turn << ",\"kind\":\"meal\",\"actor_id\":" << meal->actor_id
                     << ",\"eaten\":" << meal->eaten << ",\"deficit_after\":" << meal->deficit_after << "}\n";
        occupation.enter(world, actor, turn, evidence);
        if (household_lifecycle_enabled) {
            Row newborn = missing;
            try {
                newborn = reproduction.attempt(region, object, actor, turn,
                                               opening.costs[region], next_agents_count, histories);
            } catch (const std::exception& error) {
                throw std::runtime_error("Birth path failed at turn " + std::to_string(turn)
                    + " region " + std::to_string(region) + " actor "
                    + std::to_string(world.actors.ids[actor]) + ": " + error.what());
            }
            if (newborn != missing) {
                order.record_birth(world, actor, newborn);
                households.record_birth(world, region, actor, newborn);
                ++next_agents_count;
                evidence << "{\"turn\":" << turn << ",\"kind\":\"birth\",\"parent_id\":"
                         << world.actors.ids[actor] << ",\"agent_id\":"
                         << world.source.integer(world.field(world.resolve(newborn), "id")) << "}\n";
            }
            double capacity = world.regions.max_agents_present[region]
                ? world.regions.max_agents[region] : 400;
            bool starved = false;
            double inheritance_income = 0;
            if (mortality.attempt(region, actor, turn, opening.costs[region], end - begin,
                                  capacity, &starved, &inheritance_income,
                                  trade_routes.get(), rng_audit, &evidence)) {
                histories.record_death(region, starved, mortality.last_death_was_disease());
                closeout.record_inheritance(region, inheritance_income);
                evidence << "{\"turn\":" << turn << ",\"kind\":\"death\",\"actor_id\":"
                         << world.actors.ids[actor] << "}\n";
            }
        }
        if (world.actors.alive[actor]) ++next_agents_count;
    }
    return next_agents_count;
}

void CoreLoop::step_settled_region(Row region, bool provincial, uint64_t turn, bool rng_audit,
                                   FarmMarketView* market_farms, RecordWriter& evidence) {
    assess_fixed_cash_tax(world, obligations, RegionRow(region), turn, evidence);
    opening.publish_prices(world, region);
    decide_market_concessions(world, funds, region, turn);
    if (world.regional_trade_enabled && trade_routes) trade_routes->repoint_traders(region);
    std::unique_ptr<WorldMarketPrice> market_price;
    std::vector<int64_t> food_bids;
    std::vector<double> food_before_first_auction;
    int64_t local_food_bought = 0;
    int64_t food_market_bids = 0, food_market_asks = 0;
    double public_food_bought = 0;
    double food_market_paid = 0, food_market_reference = 0;
    bool early_food_sample = false;
    wealth.clear_region(world, region);
    {
        Row tile = world.regions.objects[region];
        if (world.flag(tile, "era1_2_tech_enabled") && turn == 1 && !world.regions.wilderness[region]
                && !world.flag(tile, "_starter_inv_seeded")) {
            world.set_attribute(tile, "_starter_inv_seeded", world.source.add_boolean(true));
            const uint32_t wood_id = world.commodity_id("wood");
            const uint32_t cloth_id = world.commodity_id("cloth");
            const uint32_t furn_id = world.commodity_id("furniture");
            const uint32_t tools_id = world.commodity_id("tools");
            const uint32_t porc_id = world.commodity_id("porcelain");
            for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
                Row a = world.regions.actor_roster[pos];
                if (!world.actors.alive[a] || world.has_actor_role(a, CorporationRole)
                        || world.has_actor_role(a, GovernmentRole)) continue;
                if (world.has_actor_role(a, NativeChildRole) && double(turn) - world.actors.birth_round[a] < 14.0) continue;
                const Row ibeg = world.actors.inventory_offsets[a];
                const Row iend = world.actors.inventory_offsets[a + 1];
                uint64_t h = world.actors.ids[a] * 11400714819323198485ULL ^ (uint64_t(region) * 2654435761ULL);
                auto seed_good = [&](uint32_t gid, double qty) {
                    if (gid == missing || gid >= iend - ibeg || qty <= 0.0) return;
                    if (world.actors.inventory[ibeg + gid] < qty) {
                        world.actors.inventory[ibeg + gid] = qty;
                        world.set_actor_inventory_graph_number(a, gid, qty);
                    }
                };
                seed_good(wood_id, double(1 + (h % 4)));
                h = (h >> 17) ^ (h * 0x9e3779b97f4a7c15ULL);
                if ((h % 100) < 75) seed_good(cloth_id, double(1 + ((h / 100) % 2)));
                h = (h >> 17) ^ (h * 0x9e3779b97f4a7c15ULL);
                if ((h % 100) < 65) seed_good(furn_id, 1.0);
                h = (h >> 17) ^ (h * 0x9e3779b97f4a7c15ULL);
                if ((h % 100) < 45) seed_good(tools_id, 1.0);
                h = (h >> 17) ^ (h * 0x9e3779b97f4a7c15ULL);
                if ((h % 100) < 30) seed_good(porc_id, 1.0);
            }
        }
        if (world.flag(tile, "era1_2_tech_enabled") && turn > 0 && !world.regions.wilderness[region]) {
            auto last_log_val = [&](std::string_view log_attr, std::string_view gname) -> double {
                Row lg = world.attribute(tile, log_attr);
                if (lg == missing || world.source.is_null(lg)) return 0.0;
                Row items = world.source.field(world.resolve(lg), "items");
                for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                    Row pair = world.source.child(items, k);
                    Row kobj = world.resolve(world.source.child(pair, 0));
                    std::string_view ks;
                    if (world.source.nodes[kobj].tag == 's') ks = world.source.string(kobj);
                    else if (world.source.nodes[kobj].tag == 'o') {
                        Row kn = world.source.find(kobj, "name");
                        if (kn != missing) ks = world.source.string(kn);
                    }
                    if (ks != gname) continue;
                    Row ser = world.resolve(world.source.child(pair, 1));
                    Row vals = world.source.nodes[ser].tag == 'l' ? ser : world.source.field(ser, "items");
                    if (world.source.nodes[vals].count > 0)
                        return std::max(0.0, world.source.numeric(world.source.child(vals, world.source.nodes[vals].count - 1)));
                    break;
                }
                return 0.0;
            };
            Row xp_ref = world.attribute(tile, "tech_xp");
            if (xp_ref == missing || world.source.is_null(xp_ref)) {
                xp_ref = world.new_dictionary();
                world.set_attribute(tile, "tech_xp", xp_ref);
            }
            Row xp_dict = world.resolve(xp_ref);
            auto get_xp = [&](std::string_view key) -> double {
                Row n = world.dictionary_find(xp_dict, key);
                return (n != missing && !world.source.is_null(n)) ? world.source.numeric(n) : 0.0;
            };
            auto add_xp = [&](std::string_view key, double delta) {
                if (delta <= 0.0) return;
                world.dictionary_put(xp_dict, key, world.source.add_number(get_xp(key) + delta));
            };
            static constexpr const char* p1_goods[] = {
                "food", "wood", "furniture", "wool", "cloth",
                "iron_ore", "iron", "tools", "coal", "porcelain",
                "nitrates", "cotton", "fine_textiles", "sugar", "rum",
                "tea", "tobacco"
            };
            double trade_delta = 0.0;
            for (const char* gn : p1_goods) {
                add_xp(gn, last_log_val("production_log", gn));
                trade_delta += last_log_val("sold_log", gn);
            }
            add_xp("trade", trade_delta);

            std::unordered_set<std::string> unlocked_set;
            std::vector<Row> unlocked_rows;
            Row ul_ref = world.attribute(tile, "unlocked_techs");
            if (ul_ref != missing && !world.source.is_null(ul_ref)) {
                Row ul_obj = world.resolve(ul_ref);
                Row ul_items = world.source.nodes[ul_obj].tag == 'l' ? ul_obj : world.source.field(ul_obj, "items");
                for (uint32_t k = 0; k < world.source.nodes[ul_items].count; ++k) {
                    Row item = world.source.child(ul_items, k);
                    Row r = world.resolve(item);
                    if (world.source.nodes[r].tag == 's') {
                        unlocked_set.emplace(world.source.string(r));
                        unlocked_rows.push_back(item);
                    }
                }
            }
            auto has_terrain = [&](std::string_view gn) -> bool {
                Row tr = world.attribute(tile, "terrain");
                if (tr == missing || world.source.is_null(tr)) return false;
                Row td = world.resolve(tr);
                Row items = world.source.field(td, "items");
                for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                    Row pair = world.source.child(items, k);
                    Row kobj = world.resolve(world.source.child(pair, 0));
                    std::string_view ks;
                    if (world.source.nodes[kobj].tag == 's') ks = world.source.string(kobj);
                    else if (world.source.nodes[kobj].tag == 'o') {
                        Row kn = world.source.find(kobj, "name");
                        if (kn != missing) ks = world.source.string(kn);
                    }
                    if (ks == gn && world.source.numeric(world.source.child(pair, 1)) > 0.0) return true;
                }
                return false;
            };
            auto has_prod = [&](std::string_view gn) -> bool {
                Row cid = world.commodity_id(gn);
                if (cid == missing) return false;
                for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
                    Row a = world.regions.actor_roster[pos];
                    if (world.actors.alive[a] && world.actors.outputs[a] == cid) return true;
                }
                return false;
            };
            const bool is_river = world.flag(tile, "is_river_corridor");
            const bool has_nbrs = world.regions.neighbor_offsets[region + 1] > world.regions.neighbor_offsets[region];
            struct TechSpec {
                const char* id;
                int era;
                const char* prereq;
                const char* xp1;
                const char* xp2;
                const char* xp3;
                double threshold;
                bool geo_ok;
            };
            const bool cotton_ok = has_terrain("cotton") || has_prod("cotton");
            const bool plant_ok = has_terrain("sugar") || has_terrain("tea") || has_terrain("tobacco")
                || has_prod("sugar") || has_prod("tea") || has_prod("tobacco");
            const TechSpec specs[] = {
                {"crop_rotation", 1, nullptr, "food", nullptr, nullptr, 3500.0, true},
                {"bloomery_iron", 1, nullptr, "iron_ore", "iron", nullptr, 250.0, has_terrain("iron_ore") || has_prod("iron_ore") || has_prod("iron")},
                {"fluvial_watermills", 1, nullptr, "food", "wood", nullptr, 4000.0, is_river},
                {"selective_livestock_breeding", 1, nullptr, "wool", nullptr, nullptr, 300.0, has_terrain("wool") || has_prod("wool")},
                {"pottery_wheels_kilns", 1, nullptr, "porcelain", nullptr, nullptr, 120.0, has_terrain("porcelain")},
                {"legume_nitrogen_fixation", 2, "crop_rotation", "food", nullptr, nullptr, 12000.0, true},
                {"seed_drills", 2, "bloomery_iron", "food", "tools", nullptr, 14000.0, true},
                {"mechanized_textiles", 2, "fluvial_watermills", "cloth", nullptr, nullptr, 400.0, true},
                {"turnpikes", 2, nullptr, "trade", nullptr, nullptr, 8000.0, has_nbrs},
                {"canals", 2, "fluvial_watermills", "trade", nullptr, nullptr, 15000.0, is_river},
                // Phase 4: Era 3 Industrial Revolution technologies
                {"coal_coking", 3, "bloomery_iron", "iron", "coal", nullptr, 500.0, true},
                {"steam_engines", 3, "coal_coking", "iron", "tools", nullptr, 900.0, true},
                {"bessemer_steel", 3, "coal_coking", "iron", nullptr, nullptr, 1200.0, true},
                {"gunpowder_blasting", 3, "bloomery_iron", "iron_ore", "coal", "nitrates", 1000.0, true},
                {"cotton_ginning", 3, nullptr, "cotton", nullptr, nullptr, 350.0, cotton_ok},
                {"guano_nitrate_fertilizer", 3, "legume_nitrogen_fixation", "food", "nitrates", nullptr, 24000.0, true},
                {"plantation_processing", 3, nullptr, "sugar", "tea", "tobacco", 500.0, plant_ok},
                {"railroads", 3, "steam_engines", "trade", nullptr, nullptr, 28000.0, has_nbrs},
                // Phase 5: Era 4 Modern Mechanization, Synthetic Nitrogen & Electrification
                {"haber_bosch_nitrogen", 4, "guano_nitrate_fertilizer", "food", "coal", "nitrates", 45000.0, true},
                {"mechanized_harvesting", 4, "steam_engines", "food", "tools", "iron", 38000.0, true},
                {"mechanized_forestry", 4, "steam_engines", "wood", "tools", nullptr, 14000.0, true},
                {"mechanized_mining", 4, "gunpowder_blasting", "iron_ore", "coal", "nitrates", 4500.0, true},
                {"dynamo_electrification", 4, "bessemer_steel", "iron", "coal", "tools", 3500.0, true},
                {"continuous_ceramic_kilns", 4, "pottery_wheels_kilns", "porcelain", "coal", nullptr, 1800.0, true},
            };
            std::vector<std::pair<const char*, int>> newly;
            // Phase 3: Trade-route tech diffusion (+2.5% threshold XP per turn per
            // connected settled neighbor that has already unlocked the technology).
            const uint32_t nb0 = world.regions.neighbor_offsets[region];
            const uint32_t nb1 = world.regions.neighbor_offsets[region + 1];
            auto nbr_has_tech = [&](Row nbr, std::string_view tid) -> bool {
                Row ntile = world.regions.objects[nbr];
                Row nul = world.attribute(ntile, "unlocked_techs");
                if (nul == missing || world.source.is_null(nul)) return false;
                Row nobj = world.resolve(nul);
                Row nitems = world.source.nodes[nobj].tag == 'l' ? nobj : world.source.field(nobj, "items");
                for (uint32_t k = 0; k < world.source.nodes[nitems].count; ++k) {
                    Row r = world.resolve(world.source.child(nitems, k));
                    if (world.source.nodes[r].tag == 's' && world.source.string(r) == tid) return true;
                }
                return false;
            };
            for (const auto& sp : specs) {
                if (unlocked_set.count(sp.id)) continue;
                if (sp.prereq && !unlocked_set.count(sp.prereq)) continue;
                if (!sp.geo_ok) continue;
                int diff_cnt = 0;
                for (uint32_t ni = nb0; ni < nb1; ++ni) {
                    Row nbr = world.regions.neighbor_regions[ni];
                    if (nbr < world.regions.objects.size() && !world.regions.wilderness[nbr] && nbr_has_tech(nbr, sp.id))
                        ++diff_cnt;
                }
                if (diff_cnt > 0) add_xp(sp.xp1, 0.025 * sp.threshold * double(diff_cnt));
                double tot = get_xp(sp.xp1) + (sp.xp2 ? get_xp(sp.xp2) : 0.0) + (sp.xp3 ? get_xp(sp.xp3) : 0.0);
                if (tot >= sp.threshold) {
                    unlocked_set.insert(sp.id);
                    unlocked_rows.push_back(world.source.add_text(sp.id));
                    newly.emplace_back(sp.id, sp.era);
                }
            }
            if (!newly.empty()) {
                world.set_attribute(tile, "unlocked_techs", world.new_list(unlocked_rows));
                world.set_attribute(tile, "tech_level", world.source.add_integer(int64_t(unlocked_rows.size())));
                // Sync to owner_nation.unlocked_techs so mobility & multi-hop hooks see it
                Row nat_ref = world.attribute(tile, "owner_nation");
                if (nat_ref != missing && !world.source.is_null(nat_ref)) {
                    Row nat = world.resolve(nat_ref);
                    std::unordered_set<std::string> nat_set;
                    std::vector<Row> nat_rows;
                    Row nt = world.attribute(nat, "unlocked_techs");
                    if (nt != missing && !world.source.is_null(nt)) {
                        Row nto = world.resolve(nt);
                        Row nti = world.source.nodes[nto].tag == 'l' ? nto : world.source.field(nto, "items");
                        for (uint32_t k = 0; k < world.source.nodes[nti].count; ++k) {
                            Row item = world.source.child(nti, k);
                            Row r = world.resolve(item);
                            if (world.source.nodes[r].tag == 's') {
                                nat_set.emplace(world.source.string(r));
                                nat_rows.push_back(item);
                            }
                        }
                    }
                    for (const auto& [tid, _] : newly) {
                        if (nat_set.insert(tid).second) nat_rows.push_back(world.source.add_text(tid));
                    }
                    world.set_attribute(nat, "unlocked_techs", world.new_list(nat_rows));
                }
                // Recompute multiplicative tech_multipliers
                Row tmap = world.attribute(tile, "tech_multipliers");
                if (tmap == missing || world.source.is_null(tmap)) {
                    tmap = world.new_dictionary();
                    world.set_attribute(tile, "tech_multipliers", tmap);
                }
                Row dict = world.resolve(tmap);
                std::unordered_map<std::string, double> mults;
                for (const char* gn : p1_goods) mults[gn] = 1.0;
                // Mechanistic multipliers: only biological/knowledge diffusion techs give passive
                // tile-wide yields; all capital/fuel/input techs work via NPV machinery, coal/nitrate burn,
                // seed-drill savings, or transport capacity.
                if (unlocked_set.count("crop_rotation")) mults["food"] *= 1.10;
                if (unlocked_set.count("bloomery_iron")) mults["iron"] *= 1.15;
                if (unlocked_set.count("selective_livestock_breeding")) mults["wool"] *= 1.25;
                if (unlocked_set.count("legume_nitrogen_fixation")) mults["food"] *= 1.15;
                for (const auto& [gn, mv] : mults)
                    world.dictionary_put(dict, gn, world.source.add_number(std::round(mv * 10000.0) / 10000.0));
                // Upgrade transport capacity & max_trade_hops
                double best_cap = 0.0;
                int64_t best_hops = 0;
                if (unlocked_set.count("turnpikes")) { best_cap = std::max(best_cap, 18.0); best_hops = std::max<int64_t>(best_hops, 3); }
                if (unlocked_set.count("canals")) { best_cap = std::max(best_cap, 30.0); best_hops = std::max<int64_t>(best_hops, 4); }
                if (unlocked_set.count("railroads")) { best_cap = std::max(best_cap, 80.0); best_hops = std::max<int64_t>(best_hops, 5); }
                if (unlocked_set.count("railroads") && unlocked_set.count("dynamo_electrification")) {
                    best_cap = std::max(best_cap, 120.0);
                    best_hops = std::max<int64_t>(best_hops, 6);
                }
                if (best_cap > 0.0) {
                    Row trec = world.region_recipe(region, world.commodity_id("transport"));
                    if (trec != missing) {
                        Row cn = world.dictionary_find(trec, "capacity");
                        double cur_c = (cn != missing && !world.source.is_null(cn)) ? world.source.numeric(cn) : 10.0;
                        if (best_cap > cur_c) world.dictionary_put(trec, "capacity", world.source.add_number(best_cap));
                    }
                }
                if (best_hops > 0) {
                    Row hn = world.attribute(tile, "max_trade_hops");
                    int64_t cur_h = (hn != missing && !world.source.is_null(hn)) ? world.source.integer(hn) : 1;
                    if (best_hops > cur_h) world.set_attribute(tile, "max_trade_hops", world.source.add_integer(best_hops));
                }
                for (const auto& [tid, era] : newly) {
                    evidence << "{\"turn\":" << turn << ",\"kind\":\"tech_unlocked\",\"region\":" << region
                             << ",\"tech\":\"" << tid << "\",\"era\":" << era << "}\n";
                }
            }
            // Soil fertility replenishment from unlocked agronomy techs
            double regen_rate = 0.0, regen_cap = 0.0;
            if (unlocked_set.count("haber_bosch_nitrogen")) { regen_rate = 0.060; regen_cap = 1.60; }
            else if (unlocked_set.count("guano_nitrate_fertilizer")) { regen_rate = 0.040; regen_cap = 1.35; }
            else if (unlocked_set.count("legume_nitrogen_fixation")) { regen_rate = 0.030; regen_cap = 1.20; }
            else if (unlocked_set.count("crop_rotation")) { regen_rate = 0.015; regen_cap = 1.05; }
            if (regen_rate > 0.0 && world.regions.soil_fertility[region] < regen_cap) {
                double next_soil = std::round(std::min(regen_cap, world.regions.soil_fertility[region] + regen_rate) * 10000.0) / 10000.0;
                world.regions.soil_fertility[region] = next_soil;
                world.set_attribute(tile, "soil_fertility", world.source.add_number(next_soil));
            }
            // Phase 3: Scale-invariant NPV capital equipment adoption (every 5 turns, strictly cash-conserving)
            if (turn % 5 == 0 && !unlocked_set.empty()) {
                auto rec_p = [&](std::string_view gn, double fb) -> double {
                    Row cid = world.commodity_id(gn);
                    Row rec = cid != missing ? world.region_recipe(region, cid) : missing;
                    Row pn = rec != missing ? world.dictionary_find(rec, "price") : missing;
                    return (pn != missing && !world.source.is_null(pn)) ? std::max(0.1, world.source.numeric(pn)) : fb;
                };
                const double wood_p = std::max(0.5, rec_p("wood", 1.0));
                const double tools_p = std::max(1.0, rec_p("tools", 14.0));
                const double cpi_p = world.region_cpi(region);
                const double steel_disc = unlocked_set.count("bessemer_steel") ? 0.80 : 1.0;
                const double capital_cost = std::round((6.0 * wood_p + 2.0 * tools_p) * steel_disc * 100.0) / 100.0;
                const Row bank_row = world.regions.banks[region];
                const double rate = bank_row != missing ? std::max(0.01, banks.loan_rate(bank_row)) : 0.05;
                const double discount = rate + 0.02;
                const double annuity = (1.0 - std::pow(1.0 + discount, -24.0)) / discount;
                Row inst = world.field(tile, "_institutions");
                Row gov = inst != missing ? world.field(inst, "gov") : missing;
                Row gov_agent = (gov != missing && !world.source.is_null(gov)) ? world.field(world.resolve(gov), "agent") : missing;
                if (gov_agent != missing && !world.source.is_null(gov_agent)) {
                    gov_agent = world.resolve(gov_agent);
                    auto max_mach_for = [&](std::string_view gn) -> double {
                        double cap = 1.0;
                        if (gn == "wood") cap += 0.5 * (double(unlocked_set.count("fluvial_watermills")) + double(unlocked_set.count("bloomery_iron")));
                        else if ((gn == "iron" || gn == "tools") && unlocked_set.count("bloomery_iron")) cap += 0.5;
                        else if ((gn == "cloth" || gn == "fine_textiles") && unlocked_set.count("mechanized_textiles")) cap += 0.5;
                        else if (gn == "porcelain" && unlocked_set.count("pottery_wheels_kilns")) cap += 0.5;
                        else if (gn == "furniture" && (unlocked_set.count("fluvial_watermills") || unlocked_set.count("bloomery_iron"))) cap += 0.5;
                        if ((gn == "cotton" || gn == "fine_textiles") && unlocked_set.count("cotton_ginning")) cap += 0.5;
                        if ((gn == "sugar" || gn == "rum" || gn == "tea" || gn == "tobacco") && unlocked_set.count("plantation_processing")) cap += 0.5;
                        if (unlocked_set.count("steam_engines") && gn != "food" && gn != "gov" && gn != "none")
                            cap += 1.0;
                        if ((gn == "food" || gn == "cotton" || gn == "sugar" || gn == "tea" || gn == "tobacco")
                                && unlocked_set.count("mechanized_harvesting")) cap += 1.5;
                        if (gn == "wood" && unlocked_set.count("mechanized_forestry")) cap += 1.0;
                        if ((gn == "iron_ore" || gn == "coal" || gn == "nitrates") && unlocked_set.count("mechanized_mining")) cap += 1.0;
                        if (gn == "porcelain" && unlocked_set.count("continuous_ceramic_kilns")) cap += 1.0;
                        if (unlocked_set.count("dynamo_electrification") && gn != "food" && gn != "gov" && gn != "none")
                            cap += 1.0;
                        return std::min(4.5, cap);
                    };
                    int adopted_cnt = 0;
                    for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1] && adopted_cnt < 5; ++pos) {
                        Row a = world.regions.actor_roster[pos];
                        if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                                || world.has_actor_role(a, TraderRole) || world.actors.employers[a] != missing) continue;
                        const auto gname = world.actor_output_name(a);
                        const double max_m = max_mach_for(gname);
                        if (max_m <= 1.0) continue;
                        Row aobj = world.actors.objects[a];
                        Row mn = world.attribute(aobj, "machinery_level");
                        const double cur_m = (mn != missing && !world.source.is_null(mn)) ? world.source.numeric(mn) : 1.0;
                        if (cur_m + 0.49 > max_m) continue;
                        Row rec = world.region_recipe(region, world.actors.outputs[a]);
                        if (rec == missing) continue;
                        Row prod_n = world.dictionary_find(rec, "production");
                        const double prod = (prod_n != missing && !world.source.is_null(prod_n)) ? std::max(1.0, world.source.numeric(prod_n)) : 1.0;
                        const double price = rec_p(gname, 1.0);
                        const double scale = double(1 + world.employee_count(a));
                        const double extra_rev = price * prod * scale * 0.25 * 0.65;
                        const double reserve = std::max(6.0 * cpi_p, 2.0 * world.actor_wage(a, 0.0) * double(world.employee_count(a)));
                        if (world.actors.cash[a] - reserve < capital_cost) continue;
                        const double npv = extra_rev * annuity - capital_cost;
                        if (npv <= 0.0) continue;
                        funds.change(funds.bind(aobj), -capital_cost);
                        funds.change(funds.bind(gov_agent), capital_cost);
                        const double new_m = std::round(std::min(max_m, cur_m + 0.5) * 100.0) / 100.0;
                        world.set_attribute(aobj, "machinery_level", world.source.add_number(new_m));
                        ++adopted_cnt;
                        evidence << "{\"turn\":" << turn << ",\"kind\":\"capital_equipment_adopted\",\"region\":" << region
                                 << ",\"actor_id\":" << world.actors.ids[a] << ",\"good\":\"" << gname
                                 << "\",\"machinery_before\":" << cur_m << ",\"machinery_after\":" << new_m
                                 << ",\"capital_cost\":" << capital_cost << ",\"npv\":" << npv << "}\n";
                    }
                }
            }
        }
        if (world.flag(tile, "dummy_tech_enabled") && turn > 0) {
            Row int_n = world.attribute(tile, "dummy_tech_interval");
            Row max_n = world.attribute(tile, "dummy_tech_max_level");
            Row cur_n = world.attribute(tile, "tech_level");
            Row bonus_n = world.attribute(tile, "dummy_tech_step_bonus");
            const uint64_t interval = (int_n != missing && !world.source.is_null(int_n)) ? std::max<uint64_t>(1, uint64_t(world.source.integer(int_n))) : 20;
            const int64_t max_lvl = (max_n != missing && !world.source.is_null(max_n)) ? std::max<int64_t>(1, world.source.integer(max_n)) : 4;
            int64_t cur_lvl = (cur_n != missing && !world.source.is_null(cur_n)) ? world.source.integer(cur_n) : 0;
            const double step_bonus = (bonus_n != missing && !world.source.is_null(bonus_n)) ? world.source.numeric(bonus_n) : 0.25;
            if (turn % interval == 0 && cur_lvl < max_lvl) {
                ++cur_lvl;
                const double mult = 1.0 + double(cur_lvl) * step_bonus;
                world.set_attribute(tile, "tech_level", world.source.add_integer(cur_lvl));
                Row tmap = world.attribute(tile, "tech_multipliers");
                if (tmap == missing || world.source.is_null(tmap)) {
                    tmap = world.new_dictionary();
                    world.set_attribute(tile, "tech_multipliers", tmap);
                }
                Row dict = world.resolve(tmap);
                for (const char* gname : {"food", "wood", "furniture", "wool", "cloth", "iron_ore", "iron", "tools", "coal", "porcelain"})
                    world.dictionary_put(dict, gname, world.source.add_number(mult));
                evidence << "{\"turn\":" << turn << ",\"kind\":\"tech_unlocked\",\"region\":" << region
                         << ",\"tech\":\"dummy_productivity\",\"level\":" << cur_lvl
                         << ",\"multiplier\":" << mult << "}\n";
            }
        }
    }
    histories.begin_region(world, banks, order, region);
    if (meal_market_preview) {
        if (!provincial) pay_deposit_interest(region, turn, evidence);
        prepare_market_finance(world, banks, order, obligations, households, nutrition, consumption, work, region, turn,
                               opening.costs[region], &evidence, &market_results, &market_sales);
        corporate_governance::issue_artisan_working_capital_loans(world, banks, region, turn, evidence);
        wealth.refresh_loan_principles(world, region);
        market_price = std::make_unique<WorldMarketPrice>(world, region, "food");
        food_market_reference = market_price->displayed();
        if (market_farms) market_farms->refresh_region(world, farms, region, turn);
        auto orders = generate_meal_orders(world, order, households, nutrition, *market_farms,
            banks, region, food_market_reference, food_good, FoodAuction::BeforePayroll, turn);
        auto goods_orders = prepare_local_goods(world, banks, consumption, nutrition, order, region, turn);
        filter_market_bids(world, region, food_good, food_market_reference, turn, orders.buyers);
        for (auto& market : goods_orders)
            market.bids -= filter_market_bids(world, region, market.commodity, market.reference, turn, market.buyers);
        quote_meal_bids(world, nutrition, orders, food_market_reference, FoodAuction::BeforePayroll);
        Row first_actor = world.regions.actor_offsets[region];
        food_bids.resize(world.regions.actor_offsets[region + 1] - first_actor);
        food_before_first_auction.resize(food_bids.size());
        for (const auto& bid : orders.buyers) {
            const Row position = order.position(bid.actor) - first_actor;
            food_bids[position] = bid.quantity;
            food_before_first_auction[position] = nutrition.food_units(world, bid.actor);
        }
        std::vector<int64_t> public_seller_order(food_bids.size());
        const auto& last_asks = goods_orders.empty() ? orders.sellers : goods_orders.back().sellers;
        for (const auto& ask : last_asks) if (!ask.imported)
            public_seller_order[order.position(ask.actor) - first_actor] = ask.quantity;
        int64_t local_asks = 0;
        for (const auto& row : orders.sellers) {
            food_market_asks += row.quantity;
            if (!row.imported) local_asks += row.quantity;
        }
        bool emergency_food_surplus = false;
        if (institutions.emergency_policy(region))
            for (Row position = first_actor; position < world.regions.actor_offsets[region + 1]; ++position) {
                Row actor = world.regions.actor_roster[position];
                if (public_food_surplus(world, households, nutrition, *market_farms, actor, true) > 0) {
                    emergency_food_surplus = true;
                    break;
                }
            }
        early_food_sample = local_asks > 0 || (food_market_asks > 0 && !orders.buyers.empty()) ||
                            emergency_food_surplus;
        WorldMarketSettlement settlement(world, food_good, true, false, region, &trade_market_sales, &banks);
        auto sale = clear_meal_orders(world, std::move(orders), settlement, &evidence, turn, &market_results);
        for (Row i = 0; i < food_bids.size(); ++i) if (food_bids[i] > 0) {
            Row actor = order.rows[first_actor + i];
            food_before_first_auction[i] = std::max(0.0,
                nutrition.food_units(world, actor) - food_before_first_auction[i]);
        }
        local_food_bought = sale.units;
        food_market_paid = sale.paid;
        if (early_food_sample)
            public_food_bought = buy_public_food(region, market_price->reference(), *market_farms,
                                                 public_seller_order, evidence);
        market_price->record(turn, sale.units, sale.paid);
        settlement.save();
        clear_local_goods(world, banks, order, market_results,
                          region, turn, std::move(goods_orders), &evidence, &trade_market_sales);
    }
    if (world.production_enabled) {
        farms.ensure_frontier_farms(world, region, turn);
        try { crops.begin_region(world, farms, water, funds, region, turn, &banks); }
        catch (const std::exception& error) {
            throw std::runtime_error("Crop setup failed at turn " + std::to_string(turn)
                + " region " + std::to_string(region) + ": " + error.what());
        }
    }
    if (world.household_food_enabled || world.foraging_enabled)
        households.rebuild(world, region, turn);
    work.prepare(world, funds, nutrition, occupation, order, region, turn, &banks);
    double food_foraged = 0;
    if (world.foraging_enabled)
        food_foraged = foraging.gather_region(world, nutrition, households, work, crops,
                                               region, turn, evidence);
    if (world.production_enabled) {
        apply_machinery_depreciation(world, region, turn);
        try { crops.produce_region(world, water, work, histories, region, turn, evidence); }
        catch (const std::exception& error) {
            throw std::runtime_error("Crop production failed at turn " + std::to_string(turn)
                + " region " + std::to_string(region) + ": " + error.what());
        }
        produce_independent_goods(world, cache, order, work, histories, region, turn, evidence);
        if (market_farms) market_farms->refresh_region(world, farms, region, turn);
    }
    institutions.release_granary(world, nutrition, region, turn);
    if (world.regional_trade_enabled && trade_routes) {
        trade_routes->prearrange_harvest_offtake(region, turn);
        trade_routes->post_exports(region, turn, &market_results);
    }
    obligations.settle_region(world, region, turn, &evidence);
    occupation.pay_wages_and_dividends(world, banks, funds, region, turn, evidence);
    occupation.step_corporate_ma_and_antitrust(world, banks, funds, order, reproduction, region, turn, evidence);
    if (world.actor_roster_dirty) sync_actor_changes();
    if (meal_market_preview) {
        // The meal auction happens after income and dispatch, before residents eat.
        auto orders = generate_meal_orders(world, order, households, nutrition, *market_farms,
            banks, region, food_market_reference, food_good, FoodAuction::AfterPayroll, turn);
        Row first_actor = world.regions.actor_offsets[region];
        for (const auto& bid : orders.buyers) {
            Row i = order.position(bid.actor) - first_actor;
            food_bids[i] = std::max(food_bids[i], bid.quantity + int64_t(food_before_first_auction[i]));
        }
        for (int64_t bid : food_bids) food_market_bids += bid;
        int64_t late_asks = 0;
        for (const auto& row : orders.sellers) if (!row.imported) late_asks += row.quantity;
        food_market_asks = std::max(food_market_asks, late_asks);
        WorldMarketSettlement settlement(world, food_good, true, true, region, &trade_market_sales, &banks);
        auto sale = clear_meal_orders(world, std::move(orders), settlement, &evidence, turn, &market_results);
        local_food_bought += sale.units;
        food_market_paid += sale.paid;
        market_price->record(turn, sale.units, sale.paid);
        double ratio = food_market_asks > 0 ? double(food_market_bids) / food_market_asks
                                            : food_market_bids > 0 ? 5.0 : 1.0;
        double food_afford_cap = 0.0;
        if (ratio > 1.0 && food_market_bids > 0) {
            std::vector<double> caps;
            const Row rbegin = world.regions.actor_offsets[region];
            const Row rend = world.regions.actor_offsets[region + 1];
            for (Row pos = rbegin; pos < rend; ++pos) {
                Row actor = world.regions.actor_roster[pos];
                if (!world.actors.alive[actor] || world.has_actor_role(actor, GovernmentRole)
                    || world.has_actor_role(actor, CorporationRole) || world.has_actor_role(actor, TraderRole)) continue;
                caps.push_back(std::max(0.0, world.actors.cash[actor]));
            }
            if (!caps.empty()) {
                std::sort(caps.begin(), caps.end());
                size_t idx = caps.size() < 4 ? caps.size() - 1 : (caps.size() * 3) / 4;
                if (idx >= caps.size()) idx = caps.size() - 1;
                food_afford_cap = std::max(0.5, caps[idx]);
            }
        }
        if (food_market_asks == 0 && food_market_bids == 0) market_price->decay();
        else market_price->update(turn, ratio, food_afford_cap);
        market_price->save();
        settlement.save();
        auto samples = early_food_sample || local_food_bought
            ? MarketSamples::VolumeAndPrice : MarketSamples::Volume;
        record_market_metrics(world, region, "food", turn, food_market_bids,
                              food_market_asks, local_food_bought + public_food_bought,
                              local_food_bought ? food_market_paid : food_market_reference,
                              samples, local_food_bought);
        world.set_attribute(world.regions.objects[region], "_food_after_payroll_turn", world.source.add_integer(turn));
        world.set_attribute(world.regions.objects[region], "food_after_payroll_units", world.source.add_integer(sale.units));
    }
    step_agricultural_policy(region, turn, evidence);
    institutions.release_emergency_food(world, nutrition, region, turn);
    histories.capture_deltas(world, banks, region);
    institutions.settle_fiscal_reserve(
        world, banks, region, turn, histories, wealth, closeout, evidence);
    if (turn % 10 == 0) {
        wealth.refresh_loan_principles(world, region);
        const bool tech_en = world.flag(world.regions.objects[region], "era1_2_tech_enabled");
        double real_cost = opening.costs[region];
        if (tech_en) {
            real_cost = std::max(real_cost, 12.68 * world.region_cpi(region));
        }
        const double max_mult = tech_en ? 4.0 : 10.0;
        for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i) {
            Row actor = order.rows[i];
            if (!update_multiplier[actor]) continue;
            double funds_val = wealth.value(world, banks, actor);
            consumption.set_multiplier(actor, funds_val > real_cost ? std::clamp(std::sqrt(funds_val / real_cost), 1.0, max_mult) : 1.0);
        }
    }
    if (world.chain_immigration_enabled
            && reproduction.spawn_immigrants(region, turn, order, evidence) > 0)
        sync_actor_changes();
    institutions.provide_aid(world, nutrition, order, random, households, market_farms, region, turn);
    if (world.birth_benefits_enabled) pay_parental_leave(region, turn, evidence);
    if (world.household_food_enabled) households.allocate(world, nutrition, region);
    emit_flows(evidence);
    const size_t next_agents_count = step_region_demographics(region, turn, rng_audit, evidence);
    if (world.actor_roster_dirty) sync_actor_changes();
    if (household_lifecycle_enabled) farms.settle_succession(world, order, turn, region);
    institutions.distribute_welfare(world, nutrition, order, region, turn, &banks);
    emit_flows(evidence);
    const auto exited_traders = process_trader_exits(world, region, turn);
    for (Row actor : exited_traders) {
        nutrition.refresh_trade_inventory(world, actor);
    }
    const auto converted_traders = process_trader_conversions(world, order.rows, region, turn, next_agents_count, cache);
    for (Row actor : converted_traders) {
        nutrition.refresh_trade_inventory(world, actor);
    }
    if (!exited_traders.empty() || !converted_traders.empty())
        order.refresh_traders(world, region);
    households.rebuild(world, region, turn);
    // Python runs health after society.Live has consumed food, applied
    // births/deaths and distributed welfare. Use that finalized
    // resident ordering so hunger-driven onset and treatment see the
    // same actor sequence as Python's health phase.
    disease.step_region(world, random, funds, histories, order, region, turn);
    institutions.enforce_storage(world, households, nutrition, region, turn);
    histories.sample(world, nutrition, banks, order, opening, social, region, turn);
    histories.set_food_foraged(world, region, food_foraged);
    if (meal_market_preview) histories.set_food_purchased(world, region, local_food_bought);
}

void CoreLoop::step_world_trade_and_fx(uint64_t turn, RecordWriter& evidence) {
    if (trade_routes) trade_routes->transmit_disease(random);
    closeout.seal_unassigned(world, turn);
    if (world.regional_trade_enabled && trade_routes) {
        try {
            trade_routes->resolve_parked(turn);
            trade_routes->settle_away_trader_food(turn, evidence);
        }
        catch (const std::exception& error) {
            throw std::runtime_error("Native route dispatch failed: " + std::string(error.what()));
        }
    }
    if (forex_cycle) {
        try { forex_cycle->settle(turn); }
        catch (const std::exception& error) {
            throw std::runtime_error("Native FX settlement failed: " + std::string(error.what()));
        }
    }
    // Cross-region import sales may pay a trader whose source tile was
    // processed earlier. Seal all regional operating results after every
    // local market has cleared so those receipts enter the right turn.
    if (meal_market_preview)
        for (Row region = 0; region < settled.size(); ++region)
            if (settled[region]) market_results.seal(world, region, turn, &evidence);
    if (meal_market_preview) market_results.save(world);
    if (world.regional_trade_enabled) trade_market_sales.seal(world, histories);
    if (forex_cycle) forex_cycle->update_quotes(opening.costs);
    // Tier 1 & 2 Macro Telemetry (bank rates/CAR, FX quotes, FX reserves) gated on era1_2_tech_enabled
    std::unordered_set<Row> sampled_banks;
    for (Row r = 0; r < settled.size(); ++r) {
        if (!settled[r]) continue;
        Row tile = world.regions.objects[r];
        if (!world.flag(tile, "era1_2_tech_enabled")) continue;
        Row b = world.regions.banks[r];
        if (b != missing && sampled_banks.insert(b).second) {
            double cap = 0.0, liab = 0.0, dep = 0.0;
            banks.macro_snapshot(b, cap, liab, dep);
            Row bobj = world.bank_objects[b];
            Row fxp_n = world.attribute(bobj, "fx_pool");
            double fxp = (fxp_n != missing && !world.source.is_null(fxp_n)) ? world.source.numeric(fxp_n) : 0.0;
            double fres = 0.0;
            Row fr_n = world.attribute(bobj, "foreign_reserves");
            if (fr_n != missing && !world.source.is_null(fr_n)) {
                Row fitems = world.source.field(world.resolve(fr_n), "items");
                if (fitems != missing) {
                    for (uint32_t fi = 0; fi < world.source.nodes[fitems].count; ++fi)
                        fres += world.source.numeric(world.source.child(world.source.child(fitems, fi), 1));
                }
            }
            evidence << "{\"turn\":" << turn << ",\"kind\":\"bank_macro_sample\",\"region\":" << r
                     << ",\"rate\":" << banks.loan_rate(b) << ",\"capital\":" << cap
                     << ",\"liabilities\":" << liab << ",\"deposits\":" << dep
                     << ",\"fx_pool\":" << fxp << ",\"foreign_reserves\":" << fres << "}\n";
        }
        Row desks = world.attribute(tile, "forex_desks");
        if (desks != missing && !world.source.is_null(desks)) {
            Row src_c_n = world.attribute(tile, "home_currency");
            std::string_view src_c = (src_c_n != missing && !world.source.is_null(src_c_n)) ? world.source.string(src_c_n) : "";
            Row items = world.source.field(world.resolve(desks), "items");
            if (items != missing) {
                for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                    Row desk = world.resolve(world.source.child(world.source.child(items, i), 1));
                    Row oth_n = world.attribute(desk, "other");
                    Row mid_n = world.attribute(desk, "mid");
                    if (oth_n != missing && !world.source.is_null(oth_n) && mid_n != missing && !world.source.is_null(mid_n)) {
                        std::string_view dst_c = world.source.string(oth_n);
                        if (!src_c.empty() && !dst_c.empty() && dst_c != src_c) {
                            evidence << "{\"turn\":" << turn << ",\"kind\":\"fx_quote_sample\",\"region\":" << r
                                     << ",\"pair\":\"" << src_c << "/" << dst_c << "\",\"mid\":"
                                     << world.source.numeric(mid_n) << "}\n";
                        }
                    }
                }
            }
        }
    }
}

void CoreLoop::step_world_closeout(uint64_t turn, RecordWriter& evidence) {
    migration.plan(turn, nutrition, foraging, farms, market_results, work, market_sales, evidence);
    bool topology_changed = false;
    if (world.frontier_claims_enabled) {
        FrontierClaims claims;
        const auto claim_events = claims.apply(world, banks, reproduction, order, turn);
        for (const auto& event : claim_events) {
            evidence << "{\"turn\":" << turn << ",\"kind\":\""
                     << (event.repelled ? "frontier_claim_repelled" : "frontier_claim")
                     << "\",\"tile\":\"" << event.tile << "\",\"nation\":\""
                     << event.nation << "\",\"origin_count\":" << event.origin_count
                     << ",\"population\":" << event.population << "}\n";
            if (!event.repelled) {
                settled[event.region] = 1;
                topology_changed = true;
            }
        }
        if (topology_changed) {
            institutions.save(world);
            charity.save(world);
            schedule = TurnSchedule(world);
            institutions.refresh(world);
            charity = Charity(world, schedule);
            if (world.forex_enabled) forex_cycle = std::make_unique<ForexCycle>(world, order);
        }
    }
    // Sweep any stray cash or foreign wallets stranded on deceased agents (e.g., from
    // pre-settlement wilderness deaths or post-mortem trade/FX receipts) to their
    // settled tile's gov.agent so base money stays in active circulation (100% conserved).
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        if (world.actors.alive[actor]) continue;
        if (world.has_actor_role(actor, CorporationRole) || world.has_actor_role(actor, GovernmentRole)) continue;
        Row reg = world.actors.regions[actor];
        if (reg >= world.regions.objects.size() || world.regions.wilderness[reg]) continue;
        const double stray_cash = world.actors.cash[actor];
        const size_t wcnt = world.wallet_order_size(actor);
        bool has_wallet = false;
        for (size_t wi = 0; wi < wcnt; ++wi) {
            if (world.wallet_balance_column(world.actors.objects[actor], world.wallet_order_at(actor, wi)) > 1e-9) {
                has_wallet = true;
                break;
            }
        }
        if (stray_cash <= 1e-9 && !has_wallet) continue;
        Row inst = world.field(world.regions.objects[reg], "_institutions");
        Row gov = (inst != missing && !world.source.is_null(inst)) ? world.field(world.resolve(inst), "gov") : missing;
        Row gov_agent = (gov != missing && !world.source.is_null(gov)) ? world.field(world.resolve(gov), "agent") : missing;
        if (gov_agent == missing || world.source.is_null(gov_agent)) continue;
        gov_agent = world.resolve(gov_agent);
        if (stray_cash > 1e-9) {
            world.set_actor_cash(actor, 0.0);
            funds.change(funds.bind(gov_agent), stray_cash);
        }
        if (has_wallet) {
            Row actor_obj = world.actors.objects[actor];
            Row gov_row = world.actor_row(gov_agent);
            for (size_t wi = 0; wi < wcnt; ++wi) {
                Row wc = world.wallet_order_at(actor, wi);
                const double wb = world.wallet_balance_column(actor_obj, wc);
                if (wb <= 1e-9) continue;
                world.set_wallet_balance_column(actor_obj, wc, 0.0);
                if (gov_row != missing) {
                    world.set_wallet_balance_column(gov_agent, wc, world.wallet_balance_column(gov_agent, wc) + wb);
                } else {
                    Row wallets = world.attribute(gov_agent, "wallets");
                    if (wallets == missing || world.source.is_null(wallets)) {
                        wallets = world.new_dictionary();
                        world.set_attribute(gov_agent, "wallets", wallets);
                    }
                    const std::string& cname = world.actors.wallet_currencies[wc];
                    Row prior = world.dictionary_find(wallets, cname);
                    const double old = (prior == missing || world.source.is_null(prior)) ? 0.0 : world.source.numeric(prior);
                    world.dictionary_put(wallets, cname, world.source.add_number(old + wb));
                }
            }
        }
    }
    histories.close_world(world);
    // Claims happen after this turn's regional histories are sampled. Rebind
    // history handles only after closing those samples so a newly settled tile
    // uses active-region histories from the next turn onward.
    if (topology_changed) histories = CoreHistories(world, schedule);
    closeout.advance_world(world, turn);
    if (topology_changed) closeout.refresh(world, schedule);
    if (meal_market_preview) market_sales.refresh(world, turn);
    actor_trace.save(world, banks, nutrition, work, turn, evidence);
    if (world.actor_roster_dirty) sync_actor_changes();
    // Refresh next-turn opening caches from the post-settlement prices. This
    // matches a rebuilt engine's constructor at the saved boundary while
    // keeping the engine alive.
    opening.advance(world, turn);
    evidence << "{\"turn\":" << turn << ",\"kind\":\"native_turn_completed\"}\n";
}

void CoreLoop::step(RecordWriter& evidence) {
    const bool rng_audit = std::getenv("COC_RNG_AUDIT") != nullptr;
    if (world.turn == uint64_t(INT64_MAX)) throw std::runtime_error("Native turn clock exhausted");
    ++world.turn;
    const uint64_t turn = world.turn;
    std::unique_ptr<FarmMarketView> market_farms;
    step_opening(turn, market_farms);
    for (size_t group_index = 0; group_index < schedule.groups.size(); ++group_index) {
        const auto& group = schedule.groups[group_index];
        group_members.clear();
        for (Row region : group.regions)
            for (auto i = world.regions.actor_offsets[region]; i < world.regions.actor_offsets[region + 1]; ++i)
                group_members.push_back(order.rows[i]);
        charity.collect(world, banks, wealth, nutrition, order, institutions, group_index, turn);
        for (Row region : group.regions) {
            // Python's opening phase resets its cached random stream before
            // work and demographics use it (including immigration sponsors).
            cache.reset();
            occupation.fund_opening_payroll(world, banks, market_results, work, market_sales,
                                            funds, region, turn, evidence);
            occupation.evaluate_firm_contracts(world, region, turn);
            occupation.incorporate_firms(world, banks, funds, order, reproduction, region, turn, evidence);
            occupation.adjust_wages_and_hire(world, banks, region, turn, evidence);
            if (world.food_spoilage_enabled) crops.spoil_region(world, region, turn);
            if (!settled[region])
                step_wilderness_region(region, turn, rng_audit, evidence);
            else
                step_settled_region(region, group.provincial, turn, rng_audit, market_farms.get(), evidence);
        }
        // Province captures its membership before tiles shuffle and settles
        // interest before advancing the next province. Independent tiles only
        // settle through their market path, which the core profile disables.
        if (group.provincial && !group.regions.empty()) {
            std::unordered_set<Row> paid_banks;
            for (Row reg : group.regions) {
                Row b = world.regions.banks[reg];
                if (b == missing || !paid_banks.insert(b).second) continue;
                pay_deposit_interest(reg, turn, evidence);
            }
        }
    }
    step_world_trade_and_fx(turn, evidence);
    step_world_closeout(turn, evidence);
}
void CoreLoop::emit_flows(RecordWriter& evidence) {
    for (const auto& flow : institutions.flows) {
        evidence << "{\"turn\":" << world.turn << ",\"kind\":\"" << flow.kind << "\",\"region\":" << flow.region << ",\"actor_id\":";
        if (flow.actor == missing) evidence << "null";
        else evidence << world.actors.ids[flow.actor];
        evidence << ",\"amount\":" << flow.units << "}\n";
    }
    institutions.flows.clear();
}
void CoreLoop::save() {
    opening.save(world, &settled);
    institutions.save(world);
    water.save(world);
    farms.save(world);
    world.flush_farm_records();
    world.flush_crop_records();
    work.save(world);
    households.save(world, order);
    charity.save(world);
    world.flush_actor_retained_earnings_to_graph();
    occupation.save(world);
    world.flush_actor_primary_livelihood_to_graph();
    world.flush_actor_destinations_to_graph();
    world.flush_actor_trade_goods_to_graph();
    social.save(world);
    histories.save(world);
    nutrition.save(world);
    world.flush_actor_hunger_to_graph();
    world.flush_actor_food_turn_state_to_graph();
    world.flush_actor_food_purchased_to_graph();
    mortality.save(world);
    consumption.save(world);
    banks.save(world);
    order.save(world);
    cache.save(world);
    random.save(world);
    funds.save();
    world.flush_actor_graph_columns();
    Row state = world.source.add_collection('o', {});
    Row progress = world.source.add_number(0);
    world.source.set_integer(progress, world.turn);
    world.source.put(state, "iterations", progress);
    std::vector<uint8_t> in_roster(world.actors.ids.size());
    for (Row actor : world.regions.actor_roster) in_roster.at(actor) = 1;
    std::vector<Row> cache_order;
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor)
        if (in_roster[actor]) cache_order.push_back(actor);
    std::sort(cache_order.begin(), cache_order.end(), [&](Row a, Row b) { return world.actors.ids[a] < world.actors.ids[b]; });
    std::vector<Row> cached;
    for (Row actor : cache_order) {
        Row id = world.source.add_number(0);
        world.source.set_integer(id, world.actors.ids[actor]);
        Row value;
        if (std::isnan(wealth.cached[actor])) { value = world.source.nodes.size(); world.source.nodes.push_back({}); }
        else value = world.source.add_number(wealth.cached[actor]);
        cached.push_back(world.source.add_collection('l', {id, value}));
    }
    world.source.put(state, "wealth_cache_by_id", world.source.add_collection('l', cached));
    world.source.put(state, "version", world.source.add_integer(1));
    world.source.put(world.source.root, "native_execution", state);
    state = world.source.add_collection('o', {});
    world.source.put(state, "iterations", progress);
    world.source.set_integer(world.source.field(world.source.root, "turn"), world.turn);
    Row extra = world.dictionary(world.graph_root(), "extra");
    world.dictionary_put(extra, "turn", progress);
    world.source.put(state, "status", world.source.add_text(meal_market_preview ? "incomplete meal-market preview" : "incomplete core integration"));
    world.source.put(world.source.root, "native_core_preview", state);
}

void CoreLoop::sync_actor_changes() {
    if (!world.actor_roster_dirty) return;

    // Append runtime columns for newborn/appended actors and rebuild region
    // membership directly from in-memory order caches without flushing the
    // cold graph on every demographic turn.
    const auto appended = order.rebuild_roster_from_births(world);
    for (Row actor : appended)
        for (const auto& hook : actor_append_hooks) hook(actor);
    farms.append_actor_state(world);
    order.refresh_roster(world);
    update_multiplier.resize(world.actors.ids.size());
    for (Row actor : appended)
        update_multiplier[actor] = world.actors.alive[actor]
            && !world.flag(world.actors.objects[actor], "is_corporation");
    group_members.reserve(world.actors.ids.size());
    world.actor_roster_dirty = false;
}
}
