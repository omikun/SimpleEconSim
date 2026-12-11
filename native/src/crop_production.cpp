#include "crop_production.hpp"
#include "tool_durability.hpp"
#include "economic_ledger.hpp"
#include "ordered_arithmetic.hpp"
#include "production_helpers.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>

namespace coc {
namespace {
constexpr double seed_per_area = 6.0;
constexpr uint32_t sow_end = 2, tend_end = 6, harvest_end = 8;

Row integer(World& world, int64_t value) { return world.source.add_integer(value); }
Row number(World& world, double value) { return world.source.add_number(value); }

double attribute(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row row = world.attribute(object, key);
    return row == missing || world.source.is_null(row) ? fallback : world.source.numeric(row);
}

int64_t milli(double amount) { return std::nearbyint(amount * 1000.0); }

Row ensure_accounts(World& world, Row region) {
    Row accounts = world.attribute(world.regions.objects[region], "food_accounts");
    if (accounts != missing && !world.source.is_null(accounts)) return accounts;
    accounts = world.new_dictionary();
    world.dictionary_put(accounts, "version", integer(world, 2));
    world.dictionary_put(accounts, "reservations", world.new_dictionary());
    world.dictionary_put(accounts, "events", world.new_list({}));
    world.dictionary_put(accounts, "sequence", integer(world, 0));
    world.set_attribute(world.regions.objects[region], "food_accounts", accounts);
    return accounts;
}

struct Account {
    Row actor = missing;
    Row farm = missing;
    std::string id;
};

double balance(World& world, const Account& account, uint32_t food) {
    if (account.actor != missing)
        return world.actors.inventory[world.actors.inventory_offsets[account.actor] + food];
    return world.farms.food_milli.at(account.farm) / 1000.0;
}

void write_balance(World& world, const Account& account, uint32_t food, double amount) {
    int64_t stored = std::max<int64_t>(0, milli(amount));
    if (account.actor != missing) {
        double units = stored / 1000.0;
        size_t cell = world.actors.inventory_offsets[account.actor] + food;
        world.actors.inventory[cell] = units;
        if (world.actor_inventory_graph_is_floating(account.actor, food))
            world.set_actor_inventory_graph_number(account.actor, food, units);
        else world.set_actor_inventory_graph_integer(account.actor, food, stored);
    } else {
        world.set_farm_food(account.farm, stored);
    }
}

void record_food(World& world, Row region, uint64_t turn, std::string_view kind,
                 double units, const Account* source, const Account* destination,
                 uint32_t food, std::string_view good_name,
                 double source_before, double destination_before) {
    if (units <= 0) return;
    Row accounts = ensure_accounts(world, region);
    Row sequence = world.dictionary(accounts, "sequence");
    uint64_t next = world.source.integer(sequence) + 1;
    world.source.set_integer(sequence, next);
    const std::string tile(world.region_name(region));
    Row event = world.new_dictionary();
    world.dictionary_put(event, "id", world.source.add_text(tile + ":food:" + std::to_string(next)));
    world.dictionary_put(event, "turn", integer(world, turn));
    world.dictionary_put(event, "kind", world.source.add_text(kind));
    world.dictionary_put(event, "good", world.source.add_text(good_name));
    world.dictionary_put(event, "units", number(world, milli(units) / 1000.0));
    world.dictionary_put(event, "source", source ? world.source.add_text(source->id) : world.source.add_null());
    world.dictionary_put(event, "destination", destination ? world.source.add_text(destination->id) : world.source.add_null());
    if (source) {
        world.dictionary_put(event, "source_before", number(world, source_before));
        world.dictionary_put(event, "source_after", number(world, balance(world, *source, food)));
    }
    if (destination) {
        world.dictionary_put(event, "destination_before", number(world, destination_before));
        world.dictionary_put(event, "destination_after", number(world, balance(world, *destination, food)));
    }
    world.dictionary_put(event, "trace_event_id", world.source.add_null());
    Row events = world.source.field(world.resolve(world.dictionary(accounts, "events")), "items");
    world.source.append_child(events, event);
    if (world.source.nodes[events].count > 5000) world.source.drop_first_child(events);
}

Row reservation_book(World& world, Row region) {
    Row accounts = ensure_accounts(world, region);
    return world.dictionary(accounts, "reservations");
}

std::string reservation_key(World& world, Row farm) {
    return world.farms.ids.at(farm) + ":food";
}

double reserved(World& world, Row region, Row farm) {
    Row row = world.dictionary_find(reservation_book(world, region), reservation_key(world, farm));
    if (row == missing || world.source.is_null(row)) return 0;
    Row seed = world.dictionary_find(row, "seed");
    return seed == missing ? 0 : world.source.numeric(seed) / 1000.0;
}

void reserve_seed(World& world, Row region, Row farm, double quantity) {
    Row book = reservation_book(world, region);
    std::string key = reservation_key(world, farm);
    Row row = world.dictionary_find(book, key);
    if (row == missing || world.source.is_null(row)) {
        row = world.new_dictionary();
        world.dictionary_put(book, key, row);
    }
    int64_t requested = std::max<int64_t>(0, milli(quantity));
    int64_t balance_milli = milli(world.farms.food_milli.at(farm) / 1000.0);
    Row seed = world.dictionary_find(row, "seed");
    if (seed == missing) world.dictionary_put(row, "seed", integer(world, std::min(requested, balance_milli)));
    else world.source.set_integer(seed, std::min(requested, balance_milli));
}

void release_seed(World& world, Row region, Row farm) {
    Row row = world.dictionary_find(reservation_book(world, region), reservation_key(world, farm));
    if (row != missing && !world.source.is_null(row)) world.dictionary_erase(row, "seed");
}

double transfer(World& world, Row region, uint64_t turn, uint32_t food,
                const Account& from, const Account& to, double requested, std::string_view kind,
                bool use_reserved = false) {
    double available = balance(world, from, food);
    if (from.farm != missing && !use_reserved)
        available = std::max(0.0, available - reserved(world, region, from.farm));
    int64_t amount = std::min(std::max<int64_t>(0, milli(requested)), milli(available));
    if (amount <= 0 || from.id == to.id) return 0;
    double units = amount / 1000.0;
    double source_before = balance(world, from, food), destination_before = balance(world, to, food);
    write_balance(world, from, food, source_before - units);
    write_balance(world, to, food, destination_before + units);
    record_food(world, region, turn, kind, units, &from, &to, food, "food", source_before, destination_before);
    return units;
}

double create_food(World& world, Row region, uint64_t turn, uint32_t food,
                   const Account& destination, double requested, std::string_view kind) {
    int64_t amount = std::max<int64_t>(0, milli(requested));
    if (!amount) return 0;
    double units = amount / 1000.0, before = balance(world, destination, food);
    write_balance(world, destination, food, before + units);
    record_food(world, region, turn, kind, units, nullptr, &destination, food, "food", 0, before);
    return units;
}

double consume_food(World& world, Row region, uint64_t turn, uint32_t food,
                    const Account& source, double requested, std::string_view kind,
                    std::string_view good_name = "food") {
    int64_t amount = std::min(std::max<int64_t>(0, milli(requested)), milli(balance(world, source, food)));
    if (!amount) return 0;
    double units = amount / 1000.0, before = balance(world, source, food);
    write_balance(world, source, food, before - units);
    record_food(world, region, turn, kind, units, &source, nullptr, food, good_name, before, 0);
    return units;
}

Row operating_company(World& world, Row actor) {
    if (world.has_actor_role(actor, CorporationRole) && !world.actors.business_closed[actor]) {
        if (world.actor_output(actor) == world.commodity_id("food")) return world.actors.objects[actor];
    }
    const Row company_row = world.actors.company_owner_slots[actor];
    return company_row != missing && world.actor_output(company_row) == world.commodity_id("food")
            && !world.actors.business_closed[company_row] ? world.actors.objects[company_row] : missing;
}

double season_growth(uint32_t phase) {
    const double angle = 2 * std::acos(-1.0) * (double(phase) - 2) / 10.0;
    return std::max(.45, 1 + .45 * std::sin(angle));
}
}

CropProduction::CropProduction(World& world) {
    food = world.commodity_id("food");
    prepared_food = world.commodity_id("prepared_food");
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row item = world.source.child(goods, i);
        if (world.source.string(world.source.field(item, "name")) == "food") {
            food_name = world.source.field(item, "name");
            break;
        }
    }
    if (food == UINT32_MAX || prepared_food == UINT32_MAX)
        throw std::runtime_error("Missing crop food commodity");
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor)
        actor_rows.emplace(world.actors.ids[actor], actor);
}

void CropProduction::record_actor_food_loss(World& world, Row region, uint64_t turn, Row actor,
                                           double quantity, std::string_view kind,
                                           std::string_view reason) {
    const uint32_t food = world.commodity_id("food");
    if (food == UINT32_MAX || quantity <= 0) return;
    Account source{actor, missing, std::to_string(world.actors.ids.at(actor))};
    const double after = balance(world, source, food);
    record_food(world, region, turn, kind, quantity, &source, nullptr, food, "food", after + quantity, 0);
    Row accounts = ensure_accounts(world, region);
    Row events = world.source.field(world.resolve(world.dictionary(accounts, "events")), "items");
    Row event = world.source.child(events, world.source.nodes[events].count - 1);
    world.dictionary_put(event, "reason", world.source.add_text(reason));
}

void CropProduction::spoil_region(World& world, Row region, uint64_t turn) {
    const auto begin = world.regions.actor_offsets.at(region);
    const auto end = world.regions.actor_offsets.at(region + 1);
    for (Row position = begin; position < end; ++position) {
        const Row actor = world.regions.actor_roster[position];
        const Row object = world.actors.objects[actor];
        Account account{actor, missing, std::to_string(world.actors.ids[actor])};
        const double queued = std::max(0.0, world.actors.emergency_food_units[actor]);
        if (queued > 0) {
            write_balance(world, account, food, balance(world, account, food) + queued);
            world.actors.emergency_food_units[actor] = 0;
            world.set_attribute(object, "emergency_food_units", world.source.add_number(0));
        }

        if (!world.food_spoilage_enabled) continue;

        Row remainders = world.attribute(object, "food_loss_remainders");
        if (remainders == missing || world.source.is_null(remainders)) {
            remainders = world.new_dictionary();
            world.set_attribute(object, "food_loss_remainders", remainders);
        }
        remainders = world.resolve(remainders);
        for (const auto [good, rate, name] : {
                 std::tuple<uint32_t, double, std::string_view>{food, .001, "food"},
                 {prepared_food, .02, "prepared_food"}}) {
            Row remainder = world.dictionary_find(remainders, name);
            const double previous = remainder == missing ? 0 : world.source.numeric(remainder);
            const double exact = std::max(0.0, balance(world, account, good)) * rate + previous;
            const double units = std::floor(exact * 1000.0) / 1000.0;
            if (remainder == missing)
                world.dictionary_put(remainders, name, world.source.add_number(exact - units));
            else world.source.set_number(remainder, exact - units);
            if (units > 0) consume_food(world, region, turn, good, account, units, "storage_loss", name);
        }
    }

    if (!world.food_spoilage_enabled) return;
    for (Row farm : world.farms.region_rows.at(region)) {
        const double exact = world.farms.food_milli[farm] / 1000.0 * .0005 + world.farms.loss_remainder[farm];
        const double units = std::floor(exact * 1000.0) / 1000.0;
        world.set_farm_number(farm, "loss_remainder", exact - units);
        if (units > 0) {
            Account account{missing, farm, world.farms.ids[farm] + ":food"};
            consume_food(world, region, turn, food, account, units, "storage_loss");
        }
    }
}

double CropProduction::create_commons_food(World& world, Row region, uint64_t turn, Row actor,
                                           double quantity, double work, double capacity) {
    Account destination{actor, missing, std::to_string(world.actors.ids[actor])};
    const double created = create_food(world, region, turn, food, destination, quantity, "commons_gathering");
    if (created <= 0) return 0;
    Row accounts = ensure_accounts(world, region);
    Row events = world.source.field(world.resolve(world.dictionary(accounts, "events")), "items");
    Row event = world.source.child(events, world.source.nodes[events].count - 1);
    world.dictionary_put(event, "work", world.source.add_number(work));
    world.dictionary_put(event, "capacity", world.source.add_number(capacity));
    return created;
}

void CropProduction::append_actor(const World& world, Row actor) {
    actor_rows[world.actors.ids.at(actor)] = actor;
}

void CropProduction::begin_region(World& world, const FarmOpening& opening, const Water& water,
                                  Funds& funds, Row region, uint64_t turn, BankSettlement* banks) {
    std::string context = "region object";
    try {
    Row tile = world.regions.objects[region];
    context = "farm entries";
    const uint32_t phase = crop_phase(world, region, turn);
    const uint64_t offset = world.regions.seasonal_phase_offset[region];
    const uint64_t epoch = (turn + offset) / 10;
    const bool sowing = phase < sow_end;
    if (sowing && !world.farms.region_rows[region].empty()) {
        context = "consolidate idle farms";
        constexpr double land_price_mult = 4.0;
        constexpr double min_transfer_area = 0.05;
        const Row food_recipe = production_detail::recipe_for(world, region, "food");
        const double food_price = std::max(0.01, production_detail::recipe_number(world, food_recipe, "price"));
        const double price_per_area = food_price * land_price_mult;
        const double cash_buffer = food_price * 2.0;
        const Row bank = (banks != nullptr && region < world.regions.banks.size()) ? world.regions.banks[region] : missing;
        const double crop_yield = std::max(1.0, attribute(world, tile, "crop_yield_per_area", 120.0));
        const double soil_fert = std::max(0.1, world.regions.soil_fertility[region]);
        Row gov = world.attribute(tile, "gov");
        Row gov_agent = (gov != missing && !world.source.is_null(gov))
            ? world.attribute(world.resolve(gov), "agent") : missing;
        if (gov_agent != missing && world.source.is_null(gov_agent)) gov_agent = missing;
        if (gov_agent != missing) gov_agent = world.resolve(gov_agent);

        struct IdleFarm { Row record; Row seller_obj; std::string plot_id; };
        struct BuyerFarm { Row record; uint64_t op_id; Row payer_obj; std::string plot_id; };
        std::vector<IdleFarm> idle_farms;
        std::vector<BuyerFarm> buyer_farms;
        std::unordered_set<uint64_t> seen_buyers;
        for (Row record : world.farms.region_rows[region]) {
            const double area = world.farms.area[record];
            if (area <= 0.001) continue;
            Row owner = world.farms.operators[record];
            const bool owner_present = (owner != missing && world.actors.alive[owner]
                                        && world.actors.regions[owner] == region);
            const bool active = owner_present && opening.can_operate(world, owner, region, world.farms.plot_ids[record]);
            if (!active) {
                if (world.farms.created_turns[record] >= turn) continue;
                if (world.farms.crop_present[record] && !world.farms.crop_closed[record]) continue;
                Row seller_obj = owner_present ? world.actors.objects[owner] : gov_agent;
                if (seller_obj != missing) idle_farms.push_back({record, seller_obj, world.farms.plot_ids[record]});
            } else {
                const uint64_t op_id = world.actors.ids[owner];
                if (seen_buyers.insert(op_id).second) {
                    Row company = operating_company(world, owner);
                    Row payer_obj = company != missing ? world.resolve(company) : world.actors.objects[owner];
                    buyer_farms.push_back({record, op_id, payer_obj, world.farms.plot_ids[record]});
                }
            }
        }
        if (!idle_farms.empty() && !buyer_farms.empty()) {
            for (const auto& idle : idle_farms) {
                while (world.farms.area[idle.record] > 0.001) {
                    size_t best_idx = buyer_farms.size();
                    double best_cash = -1.0;
                    uint64_t best_id = 0;
                    for (size_t i = 0; i < buyer_farms.size(); ++i) {
                        const auto& bf = buyer_farms[i];
                        if (bf.plot_id != idle.plot_id) continue;
                        const double avail = std::max(0.0, funds.cash(funds.bind(bf.payer_obj)) - cash_buffer);
                        if (avail > best_cash + 1e-9 || (std::abs(avail - best_cash) <= 1e-9
                                && (best_idx == buyer_farms.size() || bf.op_id < best_id))) {
                            best_idx = i;
                            best_cash = avail;
                            best_id = bf.op_id;
                        }
                    }
                    if (best_idx == buyer_farms.size()) break;
                    const auto& bf = buyer_farms[best_idx];
                    const double idle_area = world.farms.area[idle.record];
                    const double needed_cost = idle_area * price_per_area;
                    if (best_cash < needed_cost && bank != missing && banks != nullptr) {
                        const double lcap = banks->lending_capacity(bank);
                        if (lcap > 0.0) {
                            const double loan_rate = banks->loan_rate(bank);
                            const double marginal_value = idle_area * std::max(1.0, crop_yield * soil_fert - seed_per_area) * food_price;
                            if (marginal_value >= needed_cost * (1.0 + loan_rate)) {
                                const double borrow_amt = std::min(needed_cost - best_cash, lcap);
                                if (borrow_amt > 0.01) {
                                    banks->issue_loan(world, bank, bf.payer_obj, borrow_amt, borrow_amt, turn, region);
                                    best_cash = std::max(0.0, funds.cash(funds.bind(bf.payer_obj)) - cash_buffer);
                                }
                            }
                        }
                    }
                    if (best_cash < min_transfer_area * price_per_area) break;
                    const double affordable = best_cash / price_per_area;
                    const double transfer_area = std::min(idle_area, affordable);
                    if (transfer_area < min_transfer_area && transfer_area < idle_area - 1e-6) break;
                    const double cost = transfer_area * price_per_area;
                    funds.change(funds.bind(bf.payer_obj), -cost);
                    funds.change(funds.bind(idle.seller_obj), cost);
                    release_seed(world, region, idle.record);
                    const bool full = transfer_area >= idle_area - 1e-6;
                    const double idle_storage = world.farms.storage_capacity[idle.record];
                    const int64_t idle_food = world.farms.food_milli[idle.record];
                    double t_area = 0.0, t_storage = 0.0;
                    int64_t t_food = 0;
                    if (full) {
                        t_area = idle_area;
                        t_storage = idle_storage;
                        t_food = idle_food;
                        world.set_farm_number(idle.record, "area", 0.0);
                        world.set_farm_number(idle.record, "storage_capacity", 0.0);
                        world.set_farm_food(idle.record, 0.0);
                    } else {
                        const double frac = transfer_area / idle_area;
                        t_area = transfer_area;
                        t_storage = idle_storage * frac;
                        t_food = int64_t(std::llround(double(idle_food) * frac));
                        world.set_farm_number(idle.record, "area", std::max(0.0, idle_area - t_area));
                        world.set_farm_number(idle.record, "storage_capacity", std::max(0.0, idle_storage - t_storage));
                        world.set_farm_food(idle.record, double(std::max<int64_t>(0, idle_food - t_food)));
                    }
                    world.set_farm_number(bf.record, "area", world.farms.area[bf.record] + t_area);
                    world.set_farm_number(bf.record, "storage_capacity", world.farms.storage_capacity[bf.record] + t_storage);
                    world.set_farm_food(bf.record, double(world.farms.food_milli[bf.record] + t_food));
                }
            }
        }
        // Progressive Land Tax on consolidated estates (> 3.0 acres) once per crop cycle (phase == 0)
        // Small family farms (<= 3.0) are exempt; revenue goes to local gov_agent (100% cash-conserving).
        if (phase == 0 && world.flag(tile, "era1_2_tech_enabled") && gov_agent != missing) {
            const double cpi = world.region_cpi(region);
            std::unordered_map<Row, double> owner_area;
            for (Row record : world.farms.region_rows[region]) {
                const double a = world.farms.area[record];
                if (a <= 0.001) continue;
                Row op = world.farms.operators[record];
                if (op == missing || !world.actors.alive[op] || world.actors.regions[op] != region) continue;
                Row comp = operating_company(world, op);
                Row payer = comp != missing ? world.resolve(comp) : world.actors.objects[op];
                owner_area[payer] += a;
            }
            for (const auto& [payer, tot_area] : owner_area) {
                if (tot_area <= 3.0) continue;
                const double b1 = std::min(tot_area, 10.0) - 3.0;
                const double b2 = std::max(0.0, tot_area - 10.0);
                const double due = std::round((b1 * 0.50 + b2 * 1.25) * cpi * 100.0) / 100.0;
                if (due < 0.50) continue;
                Row pacct = funds.bind(payer);
                if (funds.cash(pacct) < due && bank != missing && banks != nullptr && !banks->is_frozen(bank)) {
                    const double dep = std::min(banks->accessible_deposits(bank, payer), due - funds.cash(pacct));
                    if (dep > 0.0) banks->withdraw(world, bank, payer, dep, {region, turn, "progressive_land_tax"});
                }
                const double paid = std::min(due, std::max(0.0, funds.cash(pacct) - cpi));
                if (paid >= 0.25) {
                    funds.change(pacct, -paid);
                    funds.change(funds.bind(gov_agent), paid);
                }
            }
        }
    }
    struct FarmRow { Row record, actor, company; double area; std::string id, plot; };
    std::vector<FarmRow> operations;
    OrderedArithmetic active_area_sum, ordinary_need_sum;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.flag(world.actors.objects[actor], "is_corporation")
                || world.flag(world.actors.objects[actor], "is_government")) continue;
        double need = world.actors.calorie_need_kcal[actor];
        ordinary_need_sum.add(std::max(1.0, std::ceil(need / 500.0)), false);
    }
    for (Row record : world.farms.region_rows[region]) {
        context = "read farm row " + std::to_string(record);
        Row owner = world.farms.operators[record];
        if (owner == missing || world.actors.regions[owner] != region) continue;
        double area = world.farms.area[record];
        Row company = operating_company(world, owner);
        context = "write farm employer " + std::to_string(record);
        world.set_farm_employer(record, company == missing, world.actors.ids[owner]);
        context = "read farm id " + std::to_string(record);
        const std::string id = world.farms.ids[record];
        context = "read farm plot " + std::to_string(record);
        const std::string plot = world.farms.plot_ids[record];
        context = "check farm operation " + std::to_string(record);
        if (opening.can_operate(world, owner, region, plot)) active_area_sum.add(area, true);
        operations.push_back({record, owner, company, area, id, plot});
    }
    const double active_area = active_area_sum.value();
    const double ordinary_need = ordinary_need_sum.value();
    const double yield_per_area = std::max(.001, attribute(world, tile, "crop_yield_per_area", 120));
    const double until_harvest = phase == 6 ? 1 : ((6 + 10 - phase) % 10 ? (6 + 10 - phase) % 10 : 10);
    bool tile_has_seed_drills = false;
    if (world.flag(tile, "era1_2_tech_enabled")) {
        Row ul = world.attribute(tile, "unlocked_techs");
        if (ul != missing && !world.source.is_null(ul)) {
            Row uobj = world.resolve(ul);
            Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
            for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                Row r = world.resolve(world.source.child(uitems, k));
                if (world.source.nodes[r].tag == 's' && world.source.string(r) == "seed_drills") {
                    tile_has_seed_drills = true;
                    break;
                }
            }
        }
    }
    const double eff_seed_per_area = tile_has_seed_drills ? seed_per_area * 0.75 : seed_per_area;
    for (const auto& item : operations) {
        context = "plan farm " + item.id;
        if (world.farms.crop_present[item.record] && world.farms.crop_epoch_present[item.record]
                && world.farms.crop_epochs[item.record] == epoch) continue;
        if (!sowing || !opening.can_operate(world, item.actor, region, item.plot)) continue;
        double share = ordinary_need * item.area / std::max(.001, active_area);
        double farm_stock = world.farms.food_milli[item.record] / 1000.0;
        double operator_stock = world.actors.inventory[world.actors.inventory_offsets[item.actor] + food];
        double company_stock = item.company == missing ? 0 : world.actors.inventory[
            world.actors.inventory_offsets[actor_rows.at(world.source.integer(world.field(item.company, "id")))] + food];
        double stock_at_harvest = std::max(0.0, farm_stock + operator_stock + company_stock - share * until_harvest);
        double factor = crop_yield_factor(world, water, region,
                    item.company == missing ? item.actor : actor_rows.at(world.source.integer(world.field(item.company, "id"))),
                    item.plot, turn);
        double net_yield = std::max(.001, yield_per_area * std::max(.001, factor) - eff_seed_per_area);
        double subsistence_desired = std::max(0.0, share * 11 - stock_at_harvest);
        double commercial_cap = std::max(share * 22.0, item.area * net_yield * 1.25);
        double commercial_desired = std::max(0.0, commercial_cap - stock_at_harvest);
        double desired = std::max(subsistence_desired, commercial_desired);
        double planned_area = std::min(item.area, desired / net_yield);
        if (world.flag(world.regions.objects[region], "era1_2_tech_enabled") && stock_at_harvest > 18.0) {
            Row frec = world.region_recipe(region, food);
            Row fpn = frec != missing ? world.dictionary_find(frec, "price") : missing;
            const double fp = (fpn != missing && !world.source.is_null(fpn)) ? world.source.numeric(fpn) : 1.0;
            if (fp < 0.50) {
                const double cut = 0.35 * std::clamp((0.50 - fp) / 0.45, 0.0, 1.0);
                planned_area *= (1.0 - cut);
            }
        }
        world.set_farm_planting_plan(item.record, turn, planned_area, share, stock_at_harvest);

        release_seed(world, region, item.record);
        const double seed_need = planned_area * eff_seed_per_area;
        const double missing_seed = std::max(0.0, seed_need - world.farms.food_milli[item.record] / 1000.0);
        Account farm_account{missing, item.record, item.id};
        Account operator_account{item.actor, missing, std::to_string(world.actors.ids[item.actor])};
        if (item.company != missing) {
            uint64_t id = world.source.integer(world.field(item.company, "id"));
            Account company_account{actor_rows.at(id), missing, std::to_string(id)};
            transfer(world, region, turn, food, company_account, farm_account, missing_seed, "seed_purchase_from_owned_stock");
            double still_missing = std::max(0.0, seed_need - world.farms.food_milli[item.record] / 1000.0);
            transfer(world, region, turn, food, operator_account, farm_account, still_missing, "owner_seed_contribution");
        } else {
            transfer(world, region, turn, food, operator_account, farm_account, missing_seed, "seed_purchase_from_owned_stock");
        }
        const double planted = std::min(planned_area, world.farms.food_milli[item.record] / 1000.0 / eff_seed_per_area);
        if (planted <= 0) continue;
        const double seed_used = consume_food(world, region, turn, food, farm_account,
                                              planted * eff_seed_per_area, "seed_use");
        world.start_crop(item.record, epoch, planted, seed_used);
    }
    } catch (const std::exception& error) {
        throw std::runtime_error(context + ": " + error.what());
    }
}

void CropProduction::produce_region(World& world, const Water& water,
                                    const WorkAllocation& work, CoreHistories& histories,
                                    Row region, uint64_t turn, RecordWriter& evidence) {
    const uint32_t phase = crop_phase(world, region, turn);
    const std::string label = phase < sow_end ? "sow" : phase < tend_end ? "tend"
                              : phase < harvest_end ? "harvest" : "fallow";
    const double crop_yield = attribute(world, world.regions.objects[region], "crop_yield_per_area", 120);
    for (Row record : world.farms.region_rows[region]) {
        if (!world.farms.crop_present[record] || world.farms.crop_closed[record]) continue;
        if (world.farms.crop_last_turn_present[record]
                && world.farms.crop_last_turns[record] == turn) continue;
        world.set_crop_integer(record, "last_turn", turn);
        const std::string& id = world.farms.ids[record];
        const uint64_t operator_id = world.farms.operator_ids[record];
        Row operator_row = world.farms.operators[record];
        const double supplied = work.farm_hours(record);
        world.record_farm_work(record, turn, supplied);
        const double area = world.farms.crop_planted_area[record];
        Row producer = operator_row;
        if (world.farms.employer_present[record] && !world.farms.employer_is_null[record])
            producer = world.farms.employers[record];
        double productivity = crop_work_productivity(world, region, producer, phase, area);
        productivity *= tool_durability::ensure_and_efficiency(world, region, producer, false);
        if (supplied > 0.0)
            tool_durability::degrade_farmer_over_time(world, region, producer);
        if (label != "fallow") {
            std::string field = label + "_work";
            const double worked = label == "sow" ? world.farms.crop_sow_work[record]
                : label == "tend" ? world.farms.crop_tend_work[record] : world.farms.crop_harvest_work[record];
            world.set_crop_number(record, field, worked + supplied * productivity);
        }
        if (label == "tend") {
            const double growth = world.farms.crop_growth_sum[record]
                + crop_yield_factor(world, water, region, producer,
                    world.farms.plot_ids[record], turn)
                    * season_growth(phase);
            world.set_crop_number(record, "growth_sum", growth);
            world.set_crop_integer(record, "growth_count", world.farms.crop_growth_counts[record] + 1);
        }
        if (label == "harvest") {
            bool tile_has_seed_drills = false, tile_has_guano = false, tile_has_haber = false, tile_has_mech_harv = false;
            Row htile = world.regions.objects[region];
            if (world.flag(htile, "era1_2_tech_enabled")) {
                Row ul = world.attribute(htile, "unlocked_techs");
                if (ul != missing && !world.source.is_null(ul)) {
                    Row uobj = world.resolve(ul);
                    Row uitems = world.source.nodes[uobj].tag == 'l' ? uobj : world.source.field(uobj, "items");
                    for (uint32_t k = 0; k < world.source.nodes[uitems].count; ++k) {
                        Row r = world.resolve(world.source.child(uitems, k));
                        if (world.source.nodes[r].tag != 's') continue;
                        auto ts = world.source.string(r);
                        if (ts == "seed_drills") tile_has_seed_drills = true;
                        else if (ts == "guano_nitrate_fertilizer") tile_has_guano = true;
                        else if (ts == "haber_bosch_nitrogen") tile_has_haber = true;
                        else if (ts == "mechanized_harvesting") tile_has_mech_harv = true;
                    }
                }
            }
            double potential = world.farms.crop_potential[record];
            bool farm_mechanized = false;
            if (operator_row != missing && tile_has_mech_harv) {
                Row mn = world.attribute(world.actors.objects[operator_row], "machinery_level");
                if (mn != missing && !world.source.is_null(mn) && world.source.numeric(mn) > 1.01)
                    farm_mechanized = true;
            }
            if (potential < 0) {
                const double growth = world.farms.crop_growth_sum[record] /
                    std::max(1.0, double(world.farms.crop_growth_counts[record]));
                const double sow_mult = tile_has_seed_drills ? 1.30 : 1.0;
                const double establishment = std::min(1.0, (world.farms.crop_sow_work[record] * sow_mult) / std::max(.001, area));
                const double tending_ratio = world.farms.crop_tend_work[record] / std::max(.001, area * 2);
                const double tending = std::min(1.0, tending_ratio);
                const double intensive_bonus = std::min(0.20, 0.15 * std::log1p(std::max(0.0, tending_ratio - 1.0)));
                potential = area * crop_yield * growth * establishment * (.65 + .35 * tending + intensive_bonus);
                if (operator_row != missing) {
                    const Row nit_id = world.commodity_id("nitrates");
                    const Row coal_id = world.commodity_id("coal");
                    const Row inv_beg = world.actors.inventory_offsets[operator_row];
                    const Row inv_end = world.actors.inventory_offsets[operator_row + 1];
                    const bool has_nit = nit_id != missing && nit_id < inv_end - inv_beg && world.actors.inventory[inv_beg + nit_id] >= 1.0;
                    const bool has_coal = coal_id != missing && coal_id < inv_end - inv_beg && world.actors.inventory[inv_beg + coal_id] >= 1.0;
                    if (tile_has_haber && (has_nit || has_coal)) {
                        const Row use_id = has_nit ? nit_id : coal_id;
                        world.actors.inventory[inv_beg + use_id] -= 1.0;
                        world.set_actor_inventory_graph_number(operator_row, uint32_t(use_id),
                            world.actors.inventory[inv_beg + use_id]);
                        potential *= 1.45;
                    } else if (tile_has_guano && has_nit) {
                        world.actors.inventory[inv_beg + nit_id] -= 1.0;
                        world.set_actor_inventory_graph_number(operator_row, uint32_t(nit_id),
                            world.actors.inventory[inv_beg + nit_id]);
                        potential *= 1.35;
                    }
                    // Mechanized harvesting: requires farm machinery_level > 1.0 + coal fuel burn
                    if (farm_mechanized && coal_id != missing && coal_id < inv_end - inv_beg
                            && world.actors.inventory[inv_beg + coal_id] >= 1.0) {
                        world.actors.inventory[inv_beg + coal_id] -= 1.0;
                        world.set_actor_inventory_graph_number(operator_row, uint32_t(coal_id),
                            world.actors.inventory[inv_beg + coal_id]);
                        potential *= 1.25;
                    }
                }
                world.set_crop_number(record, "potential", potential);
            }
            const double harv_eff = farm_mechanized ? 1.40 : 1.0;
            const double fraction = std::min(1.0, (world.farms.crop_harvest_work[record] * harv_eff) / std::max(.001, area * 1.5));
            const double before_harvested = world.farms.crop_harvested[record];
            const double units = std::max(0.0, potential * fraction - before_harvested);
            if (units > 0) {
                Account farm_account{missing, record, id};
                const double created = create_food(world, region, turn, food, farm_account, units, "harvest");
                world.set_crop_number(record, "harvested", before_harvested + created);
                world.set_farm_number(record, "harvest_total", world.farms.harvest_total[record] + created);
                reserve_seed(world, region, record, world.farms.area[record] * seed_per_area);
                if (operator_row != missing) {
                    Row recipient = operating_company(world, operator_row);
                    Row recipient_row = recipient == missing ? operator_row
                        : actor_rows.at(world.source.integer(world.field(recipient, "id")));
                    Account recipient_account{recipient_row, missing, std::to_string(world.actors.ids[recipient_row])};
                    transfer(world, region, turn, food, farm_account, recipient_account,
                             balance(world, farm_account, food) - reserved(world, region, record), "harvest_withdrawal");
                    EconomicEvent event{};
                    event.kind = "production";
                    event.turn = turn;
                    event.recipient = world.actors.ids[recipient_row];
                    event.good = food_name;
                    event.quantity = created;
                    record_economic_event(world, world.regions.objects[region], event);
                }
                histories.set_production(region, food, created);
                evidence << "{\"turn\":" << turn << ",\"kind\":\"crop_harvest\",\"actor_id\":"
                         << (operator_row == missing ? operator_id : world.actors.ids[operator_row]) << ",\"farm_id\":\"" << id
                         << "\",\"units\":" << created << ",\"potential\":" << potential
                         << ",\"harvest_work\":" << world.farms.crop_harvest_work[record] << "}\n";
            }
            if (phase == 7) world.set_crop_closed(record, true);
        }
    }
    // Private farm surplus spoilage (5%/turn on surplus above 12.0 subsistence reserve when stock > 24.0 cap)
    if (world.flag(world.regions.objects[region], "era1_2_tech_enabled")) {
        for (Row pos = world.regions.actor_offsets[region]; pos < world.regions.actor_offsets[region + 1]; ++pos) {
            Row a = world.regions.actor_roster[pos];
            if (!world.actors.alive[a] || world.has_actor_role(a, GovernmentRole)
                    || world.has_actor_role(a, TraderRole)) continue;
            if (world.actors.outputs[a] != food) continue;
            const Row beg = world.actors.inventory_offsets[a];
            const Row end = world.actors.inventory_offsets[a + 1];
            if (food < end - beg && world.actors.inventory[beg + food] > 24.0) {
                const double spoil = (world.actors.inventory[beg + food] - 12.0) * 0.05;
                if (spoil > 0.0) {
                    world.actors.inventory[beg + food] = std::max(12.0, world.actors.inventory[beg + food] - spoil);
                    world.set_actor_inventory_graph_number(a, uint32_t(food), world.actors.inventory[beg + food]);
                }
            }
        }
    }
}
}
