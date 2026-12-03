#include "household_migration.hpp"
#include "gameplay_schema.hpp"
#include "market_credit.hpp"
#include "market_outlook.hpp"
#include "meal_orders.hpp"
#include "trade_routes.hpp"
#include <algorithm>
#include <unordered_set>

namespace coc {
namespace {
Row list_items(World& world, Row object) {
    return object == missing || world.source.is_null(object) ? missing
        : world.source.field(world.resolve(object), "items");
}

Row find_region(const World& world, std::string_view name) {
    for (Row region = 0; region < world.regions.names.size(); ++region)
        if (world.regions.names[region] == name) return region;
    return missing;
}

Row government(World& world, Row region) {
    Row institutions = world.field(world.regions.objects[region], "_institutions");
    if (institutions == missing || world.source.is_null(institutions)) return missing;
    Row gov = world.field(institutions, "gov");
    return gov == missing || world.source.is_null(gov) ? missing : world.resolve(gov);
}

void update_citizens(World& world, Row region, uint64_t id, bool add) {
    Row gov = government(world, region);
    if (gov == missing) return;
    Row citizens = world.attribute(gov, "citizen_ids");
    Row items = list_items(world, citizens);
    if (items == missing) return;
    std::vector<Row> values;
    bool found = false;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row value = world.source.child(items, i);
        if (world.source.integer(value) == id) found = true;
        else values.push_back(value);
    }
    if (add && !found) values.push_back(world.source.add_integer(int64_t(id)));
    if ((!add && found) || (add && !found)) world.source.replace_children(items, values);
}

void walletize(World& world, Row actor, std::string_view currency) {
    if (currency.empty() || world.actors.cash[actor] <= 0) return;
    const double cash = world.actors.cash[actor];
    const Row object = world.actors.objects[actor];
    world.set_wallet_balance(object, currency, world.wallet_balance(object, currency) + cash);
    world.set_actor_cash(actor, 0);
}

void decash(World& world, Row actor, std::string_view currency) {
    if (currency.empty()) return;
    const Row object = world.actors.objects[actor];
    const double balance = world.wallet_balance(object, currency);
    if (balance <= 0) return;
    world.set_wallet_balance(object, currency, 0);
    world.change_actor_cash(actor, balance);
}

void set_region_roster(World& world, ActorOrder& order) {
    std::vector<std::vector<Row>> by_region(world.regions.objects.size());
    for (Row actor : order.rows) {
        if (!world.actors.alive[actor]) continue;
        by_region.at(world.actors.regions[actor]).push_back(actor);
    }
    world.regions.actor_roster.clear();
    world.regions.actor_offsets.assign(1, 0);
    for (auto& rows : by_region) {
        world.regions.actor_roster.insert(world.regions.actor_roster.end(), rows.begin(), rows.end());
        world.regions.actor_offsets.push_back(world.regions.actor_roster.size());
    }
    order.refresh_roster(world);
}

bool move_person(World& world, BankSettlement& banks, ActorOrder& order, Households& households, Row source,
                 Row destination, Row actor, uint64_t turn) {
    if (actor == missing || !world.actors.alive[actor] || world.actors.regions[actor] != source
            || world.actors.military[actor]) return false;
    const Row person = world.actors.objects[actor];
    const Row employer = world.actors.employers[actor];
    if (employer != missing) {
        Row employees = list_items(world, world.field(world.actors.objects[employer], "employees"));
        if (employees != missing) {
            std::vector<Row> retained;
            for (uint32_t i = 0; i < world.source.nodes[employees].count; ++i) {
                Row item = world.source.child(employees, i);
                if (world.resolve(item) != person) retained.push_back(item);
            }
            world.source.replace_children(employees, retained);
        }
        world.set_attribute(person, "employer", world.source.add_null());
        world.actors.employers[actor] = missing;
        Row agreement = world.attribute(person, "labor_agreement");
        if (agreement != missing && !world.source.is_null(agreement))
            world.set_attribute(agreement, "active", world.source.add_boolean(false));
        world.actors.employee_index_dirty = true;
    }

    const Row origin_bank = world.regions.banks[source];
    const Row destination_bank = world.regions.banks[destination];
    if (origin_bank != missing) {
        const double deposit = banks.deposit_balance(origin_bank, person);
        if (deposit > 0) banks.withdraw(world, origin_bank, person, deposit,
            {source, turn, "migration_deposit_portability"});
    }
    const Row origin_currency = world.regions.home_currency_rows[source];
    if (origin_currency != missing) walletize(world, actor, world.actors.wallet_currencies[origin_currency]);

    update_citizens(world, source, world.actors.ids[actor], false);
    const bool wilderness = world.regions.wilderness[destination];
    const Row dest_currency = world.regions.home_currency_rows[destination];
    if (wilderness) {
        if (world.actors.cash[actor] > 0 && origin_currency != missing)
            walletize(world, actor, world.actors.wallet_currencies[origin_currency]);
        world.set_attribute(person, "is_homesteader", world.source.add_boolean(true));
        world.actors.homesteader[actor] = 1;
        if (world.actors.origin_nation_rows[actor] == missing && world.regions.nation_rows[source] != missing) {
            const Row nation_row = world.regions.nation_rows[source];
            world.actors.origin_nation_rows[actor] = nation_row;
            world.set_attribute(person, "origin_nation", world.source.add_text(world.nations.names[nation_row]));
        }
        world.set_attribute(person, "homestead_since", world.source.add_integer(int64_t(turn)));
        world.set_attribute(person, "last_forage_turn", world.source.add_integer(int64_t(turn)));
        world.set_attribute(person, "home_currency", world.source.add_null());
        world.set_attribute(person, "_bank_ref", world.source.add_null());
        // Frontier homesteaders default to subsistence farming unless their trade
        // matches a rich local resource deposit (e.g. mining/porcelain boom >= 1.5x).
        if (!world.has_actor_role(actor, TraderRole) && !world.has_actor_role(actor, LordRole)
                && !world.has_actor_role(actor, CorporationRole) && !world.has_actor_role(actor, GovernmentRole)) {
            const Row food_cid = world.commodity_id("food");
            const Row cur_out = world.actors.outputs[actor];
            if (food_cid != missing && cur_out != food_cid) {
                std::string_view out_name = world.actor_output_name(actor);
                double dest_bonus = 0.0;
                Row dest_tile = world.regions.objects[destination];
                Row tr = world.attribute(dest_tile, "terrain");
                if (tr != missing && !world.source.is_null(tr)) {
                    Row td = world.resolve(tr);
                    Row items = world.source.field(td, "items");
                    for (uint32_t k = 0; k < world.source.nodes[items].count; ++k) {
                        Row pair = world.source.child(items, k);
                        Row kobj = world.resolve(world.source.child(pair, 0));
                        std::string_view kname;
                        if (world.source.nodes[kobj].tag == 's') kname = world.source.string(kobj);
                        else if (world.source.nodes[kobj].tag == 'o') {
                            Row kn = world.source.find(kobj, "name");
                            if (kn != missing) kname = world.source.string(kn);
                        }
                        if (kname == out_name) { dest_bonus = world.source.numeric(world.source.child(pair, 1)); break; }
                    }
                }
                if (dest_bonus < 1.5) {
                    world.actors.outputs[actor] = food_cid;
                    world.set_attribute(person, "output", world.commodity_value(food_cid));
                    world.set_attribute(person, "primary_livelihood", world.commodity_value(food_cid));
                    world.actors.has_primary_livelihood[actor] = 1;
                    world.actors.primary_livelihood_dirty[actor] = 1;
                }
            }
        }
    } else {
        world.set_attribute(person, "is_homesteader", world.source.add_boolean(false));
        world.actors.homesteader[actor] = 0;
        world.set_attribute(person, "homestead_since", world.source.add_null());
        if (world.actors.cash[actor] > 0 && origin_currency != missing)
            walletize(world, actor, world.actors.wallet_currencies[origin_currency]);
        if (dest_currency != missing) {
            const auto currency = world.actors.wallet_currencies[dest_currency];
            world.set_attribute(person, "home_currency", world.source.add_text(currency));
            decash(world, actor, currency);
        } else world.set_attribute(person, "home_currency", world.source.add_null());
        const Row bank = world.regions.banks[destination];
        world.set_attribute(person, "_bank_ref", bank == missing ? world.source.add_null()
            : world.reference(world.bank_objects[bank]));
        update_citizens(world, destination, world.actors.ids[actor], true);
    }
    world.set_attribute(person, "region", world.source.add_text(world.regions.names[destination]));
    world.set_attribute(person, "last_migration_turn", world.source.add_integer(int64_t(turn)));
    Row assigned_plot = world.attribute(person, "assigned_plot_id");
    world.set_attribute(person, "previous_plot_id", assigned_plot == missing
        ? world.source.add_null() : assigned_plot);
    world.set_attribute(person, "assigned_plot_id", world.source.add_null());
    world.set_attribute(person, "subsistence_arrival_turn", world.source.add_integer(int64_t(turn)));
    world.set_attribute(person, "subsistence_travel_work", world.source.add_number(.5));
    world.set_attribute(person, "subsistence_journey", world.source.add_null());
    world.actors.regions[actor] = destination;
    banks.relocate_member(actor, origin_bank, destination_bank);
    households.relocate_actor(world, actor, source, destination);

    auto current = std::find(order.rows.begin(), order.rows.end(), actor);
    if (current != order.rows.end()) order.rows.erase(current);
    order.rows.push_back(actor);
    return true;
}

bool human(const World& world, Row actor) {
    return world.actors.alive[actor] && !world.has_actor_role(actor, GovernmentRole)
        && !world.has_actor_role(actor, CorporationRole);
}

bool working_adult(const World& world, Row actor, uint64_t turn) {
    if (!human(world, actor) || world.has_actor_role(actor, TraderRole) || world.has_actor_role(actor, LordRole)
            || world.actors.military[actor] || world.flag(world.actors.objects[actor], "in_workhouse")) return false;
    const Row object = world.actors.objects[actor];
    const Row social_class = world.attribute(object, "social_class");
    if (social_class != missing && !world.source.is_null(social_class)
            && world.source.nodes[social_class].tag == 's'
            && world.source.string(social_class) == "constable") return false;
    const double born = world.actors.birth_round[actor];
    const double elapsed = std::max(0.0, double(turn) - born);
    const double age = world.has_actor_role(actor, NativeChildRole) ? elapsed
        : born < 0 ? double(turn) - born
        : (world.actors.founding_age_offset[actor] > 0
            ? world.actors.founding_age_offset[actor] : 22) + elapsed;
    return age >= 14;
}

double optional_number(const World& world, Row object, std::string_view field, double fallback = 0) {
    if (object == missing || world.source.is_null(object)) return fallback;
    const Row resolved = world.resolve(object);
    const Row value = world.source.find(resolved, "fields") != missing
        ? world.attribute(object, field) : world.dictionary_find(object, field);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

double dictionary_number(World& world, Row object, std::string_view field, double fallback = 0) {
    if (object == missing || world.source.is_null(object)) return fallback;
    const Row value = world.dictionary_find(object, field);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}

bool optional_flag(const World& world, Row object, std::string_view field) {
    const Row value = world.dictionary_find(object, field);
    return value != missing && world.source.nodes[value].tag == 't';
}

std::pair<bool, std::string_view> movement_allowed(World& world, Row source, Row destination, Row actor) {
    for (Row region : {source, destination}) {
        const Row policy = world.attribute(world.regions.objects[region], "movement_policy");
        if (policy == missing || world.source.is_null(policy)) continue;
        const double enforcement = std::clamp(optional_number(world, policy, "enforcement"), 0.0, 1.0);
        const bool restricted = optional_flag(world, policy, "permit_required")
            && !world.flag(world.actors.objects[actor], "movement_permit");
        if (optional_flag(world, policy, "closed") && enforcement >= 1) return {false, "denied_passage"};
        if (restricted && enforcement > 0) return {false, "deterred_by_movement_law"};
    }
    return {true, "permitted"};
}

bool career_departure_possible(World& world, Row person, Row region) {
    const Row employer = world.actors.employers[person];
    std::string_view profession = employer == missing
        ? world.actor_output_name(person) : world.actor_output_name(employer);
    // Python's career_transitions.profession falls back from a missing actor
    // output to primary_livelihood. Keep the same fallback for quota checks;
    // otherwise an actor with a livelihood can incorrectly bypass an exhausted
    // departure budget and have a funded local offer suppress migration.
    if (employer == missing && world.actors.outputs[person] == missing
            && world.actors.has_primary_livelihood[person]) {
        const Row livelihood = world.attribute(world.actors.objects[person], "primary_livelihood");
        if (livelihood != missing && !world.source.is_null(livelihood)) {
            Row name = livelihood;
            if (world.source.nodes[world.resolve(livelihood)].tag != 's')
                name = world.source.field(world.resolve(livelihood), "name");
            if (name != missing && !world.source.is_null(name))
                profession = world.source.string(name);
        }
    }
    if (profession.empty() || profession == "none" || profession == "gov") return true;
    const Row state = world.attribute(world.regions.objects[region], "career_transition_state");
    const Row budgets = state == missing || world.source.is_null(state)
        ? missing : world.dictionary_find(state, "budgets");
    if (budgets == missing || world.source.is_null(budgets)) return false;
    const Row budget = world.dictionary_find(budgets, profession);
    if (budget == missing || world.source.is_null(budget)) return false;
    const double used = dictionary_number(world, budget, "used");
    const double quota = dictionary_number(world, budget, "quota");
    return used < quota;
}

bool funded_food_job_offer(World& world, BankSettlement& banks, const MarketResults& results,
                           Row region, Row person, double missing_food, double local_food,
                           double food_price, const WorkAllocation& work,
                           const MarketSales& sales, uint64_t turn) {
    if (!career_departure_possible(world, person, region)) return false;
    const Row bank = world.regions.banks[region];
    for (Row position = world.regions.actor_offsets[region];
         position < world.regions.actor_offsets[region + 1]; ++position) {
        const Row firm_row = world.regions.actor_roster[position];
        if (!world.actors.alive[firm_row] || !world.has_actor_role(firm_row, CorporationRole)
                || world.flag(world.actors.objects[firm_row], "business_closed")) continue;
        const Row firm = world.actors.objects[firm_row];
        const double maximum = optional_number(world, firm, "max_employees");
        const size_t employee_count = world.employee_count(firm_row);
        if (employee_count >= size_t(std::max(0.0, maximum))) continue;
        const double wage = world.actor_wage(firm_row,
            optional_number(world, firm, "wage"));
        if (wage <= 0 || wage / food_price + local_food + 1e-9 < missing_food) continue;

        size_t existing_employees = employee_count;
        if (world.actors.employers[person] == firm_row && existing_employees > 0)
            --existing_employees;
        double input_cost = 0;
        const Row output = world.actors.outputs[firm_row];
        const Row output_recipe = output == missing ? missing : world.region_recipe(region, output);
        const double input_need = dictionary_number(world, output_recipe, "numInput");
        const Row input_ref = output_recipe == missing ? missing
            : world.dictionary(output_recipe, "input");
        if (input_need > 0 && input_ref != missing && !world.source.is_null(input_ref)) {
            const Row name_row = world.source.nodes[input_ref].tag == 's' ? input_ref
                : world.source.find(input_ref, "enum") != missing
                    ? world.source.field(input_ref, "name")
                    : world.dictionary_find(input_ref, "name");
            if (name_row != missing && !world.source.is_null(name_row)) {
                const Row input_good = world.commodity_id(world.source.string(name_row));
                const Row input_recipe = world.region_recipe(region, input_good);
                const double price = dictionary_number(world, input_recipe, "price");
                const uint32_t begin = world.actors.inventory_offsets[firm_row];
                const uint32_t end = world.actors.inventory_offsets[firm_row + 1];
                const double stock = input_good != missing && input_good < end - begin
                    ? world.actors.inventory[begin + input_good] : 0;
                input_cost = std::max(0.0, input_need - stock) * std::max(0.0, price);
            }
        }
        const double target = (existing_employees + 1) * wage + input_cost;
        const double cash = std::max(0.0, world.actors.cash[firm_row]);
        const double deposits = banks.accessible_deposits(bank, firm);
        const double withdrawal = std::min(deposits, std::max(0.0, target - cash));
        const double shortfall = std::max(0.0, target - cash - withdrawal);
        double capacity = 0;
        if (shortfall > 0 && bank != missing) {
            const auto recent = results.recent(firm_row);
            const bool frozen = bank < world.bank_objects.size()
                && world.flag(world.bank_objects[bank], "is_frozen");
            if (!frozen) {
                const double available = banks.lending_capacity(bank, withdrawal);
                const int losses = int(results.loss_turns(firm_row));
                const bool recent_profit = recent.first && recent.second > 1e-9;
                MarketOutlook outlook{false, false, 0};
                if (losses >= int(max_unprofitable_borrow_turns) && !recent_profit)
                    outlook = corporate_credit_outlook(world, banks, work, sales, firm_row, turn);
                const MarketCreditInputs assessment{
                    available, recent.second, outlook.value, banks.loan_rate(bank),
                    losses, int(max_unprofitable_borrow_turns),
                    world.actors.alive[firm_row] != 0,
                    world.flag(firm, "business_closed"), false, recent.first,
                    outlook.available, outlook.known};
                const MarketCreditLimit limit = market_credit_limit(assessment);
                if (limit.available) capacity = limit.amount;
            }
        }
        if (shortfall <= capacity + 1e-9) return true;
    }
    return false;
}

void log_movement_denial(World& world, Row region, uint64_t turn, uint64_t actor,
                         std::string_view destination, std::string_view reason) {
    Row log = world.attribute(world.regions.objects[region], "subsistence_migration_log");
    if (log == missing || world.source.is_null(log)) log = world.new_list({});
    Row items = list_items(world, log);
    Row record = world.new_dictionary();
    world.dictionary_put(record, "turn", world.source.add_integer(int64_t(turn)));
    world.dictionary_put(record, "person_id", world.source.add_integer(int64_t(actor)));
    world.dictionary_put(record, "destination", world.source.add_text(destination));
    world.dictionary_put(record, "reason", world.source.add_text(reason));
    world.source.append_child(items, record);
    const uint32_t count = world.source.nodes[items].count;
    if (count > 100) world.source.drop_first_child(items);
    world.set_attribute(world.regions.objects[region], "subsistence_migration_log", log);
}
}

void HouseholdMigration::arrive(uint64_t turn) {
    if (!world.migration_enabled) return;
    bool moved_any = false;
    for (Row source = 0; source < world.regions.objects.size(); ++source) {
        Row journeys = world.attribute(world.regions.objects[source], "subsistence_journeys");
        Row items = list_items(world, journeys);
        if (items == missing) continue;
        std::vector<Row> pending;
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row move = world.resolve(world.source.child(items, i));
            Row arrival = world.dictionary_find(move, "arrival_turn");
            Row destination_name = world.dictionary_find(move, "destination");
            if (arrival == missing || destination_name == missing
                    || world.source.integer(arrival) > turn) {
                pending.push_back(world.source.child(items, i));
                continue;
            }
            const Row destination = find_region(world, world.source.string(destination_name));
            const Row elevation = destination == missing ? missing
                : world.attribute(world.regions.objects[destination], "elevation");
            if (destination == missing || (world.regions.wilderness[destination] == 0
                    && (world.flag(world.regions.objects[destination], "is_ocean")
                        || (elevation != missing && !world.source.is_null(elevation)
                            && world.source.numeric(elevation) < 0)))) {
                pending.push_back(world.source.child(items, i));
                continue;
            }
            Row member_ids = world.dictionary_find(move, "member_ids");
            if (member_ids == missing) {
                pending.push_back(world.source.child(items, i));
                continue;
            }
            Row member_items = list_items(world, member_ids);
            if (member_items == missing) {
                pending.push_back(world.source.child(items, i));
                continue;
            }
            for (uint32_t j = 0; j < world.source.nodes[member_items].count; ++j) {
                const uint64_t id = world.source.integer(world.source.child(member_items, j));
                const Row person = world.actor_object(id);
                Row actor = person == missing ? missing : world.actor_row(person);
                if (move_person(world, banks, order, households, source, destination, actor, turn)) moved_any = true;
            }
        }
        world.source.replace_children(items, pending);
    }
    if (moved_any) {
        if (world.actors.employee_index_dirty) world.rebuild_employee_index();
        set_region_roster(world, order);
        for (Row region = 0; region < world.regions.objects.size(); ++region)
            households.rebuild(world, region, turn);
    }
}

void HouseholdMigration::plan(uint64_t turn, const Nutrition& nutrition, const Foraging& foraging,
                              const FarmOpening& farms, const MarketResults& market_results,
                              const WorkAllocation& work, const MarketSales& sales,
                              RecordWriter& evidence) {
    if (!world.migration_enabled) return;
    constexpr size_t max_moves_per_region = 6;
    constexpr uint64_t cooldown = 20;
    std::unordered_map<std::string, double> reserved;
    for (Row source = 0; source < world.regions.objects.size(); ++source) {
        const Row journeys = world.attribute(world.regions.objects[source], "subsistence_journeys");
        const Row items = list_items(world, journeys);
        if (items == missing) continue;
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            const Row move = world.resolve(world.source.child(items, i));
            const Row dest = world.dictionary_find(move, "destination");
            const Row need = world.dictionary_find(move, "meal_need");
            if (dest != missing && need != missing)
                reserved[std::string(world.source.string(dest))] += world.source.numeric(need);
        }
    }

    FarmMarketView market_farms(world, farms, turn);
    std::vector<double> offered(world.actors.ids.size(), 0);

    for (Row source = 0; source < world.regions.objects.size(); ++source) {
        households.rebuild(world, source, turn);
        // Household protections can change at the turn boundary (for example,
        // when a child ages into a buyer). Python calculates seller surplus
        // lazily after rebuilding each source tile, so do the same here rather
        // than using the previous turn's household cache for migration quotes.
        for (Row position = world.regions.actor_offsets[source];
             position < world.regions.actor_offsets[source + 1]; ++position) {
            const Row actor = world.regions.actor_roster[position];
            offered[actor] = human(world, actor) && !world.has_actor_role(actor, TraderRole)
                ? public_food_surplus(world, households, nutrition, market_farms, actor, false)
                : 0;
        }
        size_t moved = 0;
        const Row tile = world.regions.objects[source];
        // Python visits rebuilt household rows in insertion order. Household
        // groups are created from residents sorted by ID, so use that stored
        // group order rather than the separately shuffled actor roster.
        const std::vector<Row> candidates = households.buyers(source);
        for (Row person : candidates) {
            if (moved >= max_moves_per_region) break;
            if (!working_adult(world, person, turn)) continue;
            const Row person_object = world.actors.objects[person];
            const Row journey = world.attribute(person_object, "subsistence_journey");
            if (journey != missing && !world.source.is_null(journey)) continue;
            std::vector<Row> family;
            for (Row member : households.family_members(world, person))
                if (human(world, member)) family.push_back(member);
            std::stable_sort(family.begin(), family.end(), [&](Row left, Row right) {
                return order.position(left) < order.position(right);
            });
            double meal_need = 0, available = 0, local_food = 0;
            std::unordered_set<Row> family_set;
            for (Row member : family) {
                meal_need += nutrition.basic(member);
                available += std::max(0.0, nutrition.food_units(world, member))
                    + std::max(0.0, nutrition.prepared_units(world, member));
                local_food += foraging.potential(world, nutrition, member, source, turn);
                family_set.insert(member);
            }
            const double missing_food = std::max(0.0, meal_need - available);

            const Row bank = world.regions.banks[source];
            const double funds = std::max(0.0, world.actors.cash[person])
                + banks.migration_available_deposit(bank, person_object);
            const Row food = world.commodity_id("food");
            const Row recipe = world.region_recipe(source, food);
            const double price = std::max(.01, recipe == missing
                ? world.regions.food_price[source] : optional_number(world, recipe, "price", world.regions.food_price[source]));
            double offered_quantity = 0;
            for (Row position = world.regions.actor_offsets[source];
                 position < world.regions.actor_offsets[source + 1]; ++position) {
                const Row seller = world.regions.actor_roster[position];
                if (!family_set.count(seller)) offered_quantity += offered[seller];
            }
            const double purchased = std::min(offered_quantity, funds / price);
            const bool subsistence_failed = missing_food > 0 && purchased + local_food < missing_food;
            const bool crowded_push = !world.regions.wilderness[source]
                && price >= 1.35
                && available < meal_need * 2.0
                && funds < meal_need * price * 4.0;
            if (!subsistence_failed && !crowded_push) continue;
            if (subsistence_failed && purchased > 0 && funded_food_job_offer(world, banks, market_results,
                    source, person, missing_food, local_food, price, work, sales, turn)) continue;

            const Row last_migration = world.attribute(person_object, "last_migration_turn");
            if (last_migration != missing && !world.source.is_null(last_migration)) {
                const uint64_t last = world.source.integer(last_migration);
                if (last > 0 && (turn < last || turn - last < cooldown)) continue;
            }

            Row neighbors = world.field(tile, "neighbors");
            if (neighbors == missing || world.source.is_null(neighbors)) continue;
            Row neighbor_items = world.source.field(world.resolve(neighbors), "items");
            struct Choice { double spare; Row region; };
            std::vector<Choice> choices;
            std::unordered_map<Row, double> closing_needs;
            for (uint32_t index = 0; index < world.source.nodes[neighbor_items].count; ++index) {
                const Row entry = world.source.child(neighbor_items, index);
                const Row destination = world.region_row(world.resolve(world.source.child(entry, 1)));
                if (destination == missing || destination == source
                        || (world.regions.wilderness[destination] && !world.wilderness_enabled)
                        || world.flag(world.regions.objects[destination], "is_ocean")
                        || optional_number(world, world.regions.objects[destination], "elevation") < 0
                        || foraging.commons_access(world, destination) <= 0) continue;
                const Row routes = world.attribute(tile, "routes");
                const Row route = routes == missing || world.source.is_null(routes) ? missing
                    : world.dictionary_find(routes, world.regions.names[destination]);
                if (route != missing && !world.source.is_null(route)
                        && !std::isfinite(route_edge_friction(world, tile,
                            world.regions.objects[destination], world.resolve(route)))) continue;
                const auto allowed = movement_allowed(world, source, destination, person);
                if (!allowed.first) {
                    log_movement_denial(world, source, turn, world.actors.ids[person],
                        world.regions.names[destination], allowed.second);
                    continue;
                }
                if (!closing_needs.count(destination)) {
                    double local = 0;
                    for (Row position = world.regions.actor_offsets[destination];
                         position < world.regions.actor_offsets[destination + 1]; ++position) {
                        const Row resident = world.regions.actor_roster[position];
                        if (human(world, resident)) {
                            const double stock = std::max(0.0, nutrition.food_units(world, resident))
                                + std::max(0.0, nutrition.prepared_units(world, resident));
                            local += std::max(0.0, nutrition.basic(resident) - stock);
                        }
                    }
                    closing_needs[destination] = local;
                }
                const double spare = foraging.capacity(world, destination, turn)
                    - closing_needs[destination] - reserved[world.regions.names[destination]];
                if (spare >= meal_need) choices.push_back({spare, destination});
            }
            if (choices.empty()) continue;
            const auto best = std::max_element(choices.begin(), choices.end(), [&](const Choice& left, const Choice& right) {
                if (left.spare != right.spare) return left.spare < right.spare;
                return world.regions.names[left.region] < world.regions.names[right.region];
            });
            const Row destination = best->region;
            Row move = world.new_dictionary();
            world.dictionary_put(move, "departure_turn", world.source.add_integer(int64_t(turn)));
            world.dictionary_put(move, "arrival_turn", world.source.add_integer(int64_t(turn + 1)));
            world.dictionary_put(move, "destination", world.source.add_text(world.regions.names[destination]));
            std::vector<Row> member_ids;
            member_ids.reserve(family.size());
            for (Row member : family) member_ids.push_back(world.source.add_integer(int64_t(world.actors.ids[member])));
            world.dictionary_put(move, "member_ids", world.new_list(member_ids));
            world.dictionary_put(move, "meal_need", world.source.add_number(meal_need));
            world.dictionary_put(move, "reason", world.source.add_text(
                foraging.commons_access(world, source) <= 0 ? "commons_closed"
                : subsistence_failed ? "local_subsistence_failed" : "crowding_pressure"));
            Row journeys = world.attribute(tile, "subsistence_journeys");
            if (journeys == missing || world.source.is_null(journeys)) journeys = world.new_list({});
            world.source.append_child(list_items(world, journeys), move);
            world.set_attribute(tile, "subsistence_journeys", journeys);
            for (Row member : family) world.set_attribute(world.actors.objects[member],
                "subsistence_journey", world.reference(move));
            reserved[world.regions.names[destination]] += meal_need;
            evidence << "{\"turn\":" << turn << ",\"kind\":\"subsistence_migration_planned\",\"region\":"
                     << source << ",\"actor_id\":" << world.actors.ids[person]
                     << ",\"destination\":\"" << world.regions.names[destination]
                     << "\",\"household_size\":" << family.size() << ",\"member_ids\":[";
            for (size_t index = 0; index < family.size(); ++index) {
                if (index) evidence << ',';
                evidence << world.actors.ids[family[index]];
            }
            evidence << "]}\n";
            ++moved;
        }
    }
}
}
