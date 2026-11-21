#include "crop_production.hpp"
#include "economic_ledger.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <cmath>
#include <string>

namespace coc {
namespace {
constexpr double seed_per_area = 6.0;
constexpr uint32_t sow_end = 2, tend_end = 6, harvest_end = 8;

Row integer(World& world, int64_t value) { return world.source.add_integer(value); }
Row number(World& world, double value) { return world.source.add_number(value); }

double value(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row row = world.dictionary_find(object, key);
    return row == missing || world.source.is_null(row) ? fallback : world.source.numeric(row);
}

double attribute(const World& world, Row object, std::string_view key, double fallback = 0) {
    Row row = world.attribute(object, key);
    return row == missing || world.source.is_null(row) ? fallback : world.source.numeric(row);
}

void set_number(World& world, Row object, std::string_view key, double amount) {
    Row old = world.dictionary_find(object, key);
    if (old == missing) world.dictionary_put(object, key, number(world, amount));
    else world.source.set_number(old, amount);
}

void set_integer(World& world, Row object, std::string_view key, int64_t amount) {
    Row old = world.dictionary_find(object, key);
    if (old == missing) world.dictionary_put(object, key, integer(world, amount));
    else world.source.set_integer(old, amount);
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
    return world.source.numeric(world.dictionary(account.farm, "food_milli")) / 1000.0;
}

void write_balance(World& world, const Account& account, uint32_t food, double amount) {
    int64_t stored = std::max<int64_t>(0, milli(amount));
    if (account.actor != missing) {
        double units = stored / 1000.0;
        size_t cell = world.actors.inventory_offsets[account.actor] + food;
        world.actors.inventory[cell] = units;
        Row inventory = world.source.field(world.resolve(world.field(world.actors.objects[account.actor], "inventory")), "items");
        Row row = world.source.child(inventory, food);
        if (world.source.nodes[row].tag == 'i') world.source.set_integer(row, stored);
        else world.source.set_number(row, units);
    } else {
        Row row = world.dictionary(account.farm, "food_milli");
        world.source.set_integer(row, stored);
    }
}

void record_food(World& world, Row region, uint64_t turn, std::string_view kind,
                 double units, const Account* source, const Account* destination,
                 uint32_t food, double source_before, double destination_before) {
    if (units <= 0) return;
    Row accounts = ensure_accounts(world, region);
    Row sequence = world.dictionary(accounts, "sequence");
    uint64_t next = world.source.integer(sequence) + 1;
    world.source.set_integer(sequence, next);
    std::string tile(world.source.string(world.field(world.regions.objects[region], "name")));
    Row event = world.new_dictionary();
    world.dictionary_put(event, "id", world.source.add_text(tile + ":food:" + std::to_string(next)));
    world.dictionary_put(event, "turn", integer(world, turn));
    world.dictionary_put(event, "kind", world.source.add_text(kind));
    world.dictionary_put(event, "good", world.source.add_text("food"));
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
    return std::string(world.source.string(world.dictionary(farm, "id"))) + ":food";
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
    int64_t balance_milli = milli(world.source.numeric(world.dictionary(farm, "food_milli")) / 1000.0);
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
    record_food(world, region, turn, kind, units, &from, &to, food, source_before, destination_before);
    return units;
}

double create_food(World& world, Row region, uint64_t turn, uint32_t food,
                   const Account& destination, double requested, std::string_view kind) {
    int64_t amount = std::max<int64_t>(0, milli(requested));
    if (!amount) return 0;
    double units = amount / 1000.0, before = balance(world, destination, food);
    write_balance(world, destination, food, before + units);
    record_food(world, region, turn, kind, units, nullptr, &destination, food, 0, before);
    return units;
}

double consume_food(World& world, Row region, uint64_t turn, uint32_t food,
                    const Account& source, double requested, std::string_view kind) {
    int64_t amount = std::min(std::max<int64_t>(0, milli(requested)), milli(balance(world, source, food)));
    if (!amount) return 0;
    double units = amount / 1000.0, before = balance(world, source, food);
    write_balance(world, source, food, before - units);
    record_food(world, region, turn, kind, units, &source, nullptr, food, before, 0);
    return units;
}

Row operating_company(World& world, Row actor) {
    if (world.flag(world.actors.objects[actor], "is_corporation")
            && !world.flag(world.actors.objects[actor], "business_closed")) {
        Row output = world.field(world.actors.objects[actor], "output");
        if (!world.source.is_null(output) && world.source.string(world.source.field(output, "name")) == "food")
            return world.actors.objects[actor];
    }
    Row company = world.attribute(world.actors.objects[actor], "company_owned");
    if (company == missing || world.source.is_null(company)) return missing;
    company = world.resolve(company);
    Row output = world.field(company, "output");
    return !world.source.is_null(output) && world.source.string(world.source.field(output, "name")) == "food"
            && !world.flag(company, "business_closed") ? company : missing;
}

double season_growth(uint32_t phase) {
    const double angle = 2 * std::acos(-1.0) * (double(phase) - 2) / 10.0;
    return std::max(.45, 1 + .45 * std::sin(angle));
}
}

CropProduction::CropProduction(World& world) {
    Row goods = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[goods].count; ++i) {
        Row item = world.source.child(goods, i);
        if (world.source.string(world.source.field(item, "name")) == "food") {
            food = world.source.integer(world.source.field(item, "value"));
            food_name = world.source.field(item, "name");
        }
    }
    if (food == UINT32_MAX) throw std::runtime_error("Missing crop food commodity");
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor)
        actor_rows.emplace(world.actors.ids[actor], actor);
}

void CropProduction::append_actor(const World& world, Row actor) {
    actor_rows[world.actors.ids.at(actor)] = actor;
}

void CropProduction::begin_region(World& world, const FarmOpening& opening, const Water& water,
                                  Row region, uint64_t turn) {
    std::string context = "region object";
    try {
    Row tile = world.regions.objects[region];
    context = "farm book";
    Row book = world.attribute(tile, "farms");
    if (book == missing || world.source.is_null(book)) return;
    context = "farm entries";
    const uint32_t phase = crop_phase(world, region, turn);
    Row offset_node = world.attribute(tile, "seasonal_phase_offset");
    const uint64_t offset = offset_node == missing || world.source.is_null(offset_node)
        ? 0 : world.source.integer(offset_node);
    const uint64_t epoch = (turn + offset) / 10;
    Row entries = world.source.field(world.resolve(book), "items");
    struct FarmRow { Row key, farm, actor, company; double area; std::string id, plot; };
    std::vector<FarmRow> operations;
    OrderedArithmetic active_area_sum, ordinary_need_sum;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (!world.actors.alive[actor] || world.flag(world.actors.objects[actor], "is_corporation")
                || world.flag(world.actors.objects[actor], "is_government")) continue;
        double need = world.source.numeric(world.field(world.actors.objects[actor], "calorie_need_kcal"));
        ordinary_need_sum.add(std::max(1.0, std::ceil(need / 500.0)), false);
    }
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        context = "read farm row " + std::to_string(i);
        Row pair = world.source.child(entries, i), key = world.source.child(pair, 0), farm = world.source.child(pair, 1);
        const uint64_t operator_id = world.source.integer(world.dictionary(farm, "operator_id"));
        auto actor = actor_rows.find(operator_id);
        if (actor == actor_rows.end() || world.actors.regions[actor->second] != region) continue;
        Row owner = actor->second;
        double area = value(world, farm, "area");
        Row company = operating_company(world, owner);
        context = "write farm employer " + std::to_string(i);
        Row resolved_farm = world.resolve(farm);
        if (world.source.find(resolved_farm, "items") == missing) {
            Row type = world.source.find(resolved_farm, "type");
            throw std::runtime_error("farm node tag=" + std::string(1, world.source.nodes[resolved_farm].tag)
                + " count=" + std::to_string(world.source.nodes[resolved_farm].count)
                + " type=" + (type == missing ? "<none>" : std::string(world.source.string(type))));
        }
        world.dictionary_put(farm, "employer_id", company == missing
            ? world.source.add_null() : world.source.add_integer(operator_id));
        context = "read farm id " + std::to_string(i);
        const std::string id(world.source.string(world.dictionary(farm, "id")));
        context = "read farm plot " + std::to_string(i);
        const std::string plot(world.source.string(world.dictionary(farm, "plot_id")));
        context = "check farm operation " + std::to_string(i);
        if (opening.can_operate(world, owner, region, plot)) active_area_sum.add(area, true);
        operations.push_back({key, farm, owner, company, area, id, plot});
    }
    const double active_area = active_area_sum.value();
    const double ordinary_need = ordinary_need_sum.value();
    const double yield_per_area = std::max(.001, attribute(world, tile, "crop_yield_per_area", 120));
    const double until_harvest = phase == 6 ? 1 : ((6 + 10 - phase) % 10 ? (6 + 10 - phase) % 10 : 10);
    const bool sowing = phase < sow_end;
    for (const auto& item : operations) {
        context = "plan farm " + item.id;
        Row crop = world.dictionary_find(item.farm, "crop");
        if (crop != missing && !world.source.is_null(crop)) {
            Row crop_epoch = world.dictionary_find(crop, "epoch");
            if (crop_epoch != missing && world.source.integer(crop_epoch) == epoch) continue;
        }
        if (!sowing || !opening.can_operate(world, item.actor, region, item.plot)) continue;
        double share = ordinary_need * item.area / std::max(.001, active_area);
        double farm_stock = value(world, item.farm, "food_milli") / 1000.0;
        double operator_stock = world.actors.inventory[world.actors.inventory_offsets[item.actor] + food];
        double company_stock = item.company == missing ? 0 : world.actors.inventory[
            world.actors.inventory_offsets[actor_rows.at(world.source.integer(world.field(item.company, "id")))] + food];
        double stock_at_harvest = std::max(0.0, farm_stock + operator_stock + company_stock - share * until_harvest);
        double desired = std::max(0.0, share * 11 - stock_at_harvest);
        double factor = crop_yield_factor(world, water, region,
                    item.company == missing ? item.actor : actor_rows.at(world.source.integer(world.field(item.company, "id"))),
                    item.plot, turn);
        double planned_area = std::min(item.area, desired / std::max(.001, yield_per_area * std::max(.001, factor) - seed_per_area));
        Row plan = world.new_dictionary();
        world.dictionary_put(plan, "turn", integer(world, turn));
        world.dictionary_put(plan, "area", number(world, planned_area));
        world.dictionary_put(plan, "expected_need_share", number(world, share));
        world.dictionary_put(plan, "expected_stock_at_harvest", number(world, stock_at_harvest));
        world.dictionary_put(item.farm, "planting_plan", plan);

        release_seed(world, region, item.farm);
        const double seed_need = planned_area * seed_per_area;
        const double missing_seed = std::max(0.0, seed_need - value(world, item.farm, "food_milli") / 1000.0);
        Account farm_account{missing, item.farm, item.id};
        Account operator_account{item.actor, missing, std::to_string(world.actors.ids[item.actor])};
        if (item.company != missing) {
            uint64_t id = world.source.integer(world.field(item.company, "id"));
            Account company_account{actor_rows.at(id), missing, std::to_string(id)};
            transfer(world, region, turn, food, company_account, farm_account, missing_seed, "seed_purchase_from_owned_stock");
            double still_missing = std::max(0.0, seed_need - value(world, item.farm, "food_milli") / 1000.0);
            transfer(world, region, turn, food, operator_account, farm_account, still_missing, "owner_seed_contribution");
        } else {
            transfer(world, region, turn, food, operator_account, farm_account, missing_seed, "seed_purchase_from_owned_stock");
        }
        const double planted = std::min(planned_area, value(world, item.farm, "food_milli") / 1000.0 / seed_per_area);
        if (planted <= 0) continue;
        const double seed_used = consume_food(world, region, turn, food, farm_account,
                                              planted * seed_per_area, "seed_use");
        crop = world.new_dictionary();
        world.dictionary_put(crop, "epoch", integer(world, epoch));
        world.dictionary_put(crop, "planted_area", number(world, planted));
        world.dictionary_put(crop, "seed_used", number(world, seed_used));
        for (auto key : {"sow_work", "tend_work", "harvest_work", "growth_sum", "harvested"})
            world.dictionary_put(crop, key, number(world, 0));
        world.dictionary_put(crop, "growth_count", integer(world, 0));
        world.dictionary_put(crop, "potential", world.source.add_null());
        world.dictionary_put(crop, "last_turn", world.source.add_null());
        world.dictionary_put(crop, "closed", world.source.add_boolean(false));
        world.dictionary_put(item.farm, "crop", crop);
    }
    } catch (const std::exception& error) {
        throw std::runtime_error(context + ": " + error.what());
    }
}

void CropProduction::produce_region(World& world, const Water& water,
                                    const WorkAllocation& work, CoreHistories& histories,
                                    Row region, uint64_t turn, RecordWriter& evidence) {
    Row book = world.attribute(world.regions.objects[region], "farms");
    if (book == missing || world.source.is_null(book)) return;
    const uint32_t phase = crop_phase(world, region, turn);
    const std::string label = phase < sow_end ? "sow" : phase < tend_end ? "tend"
                              : phase < harvest_end ? "harvest" : "fallow";
    const double crop_yield = attribute(world, world.regions.objects[region], "crop_yield_per_area", 120);
    Row entries = world.source.field(world.resolve(book), "items");
    for (uint32_t i = 0; i < world.source.nodes[entries].count; ++i) {
        Row pair = world.source.child(entries, i), key = world.source.child(pair, 0), farm = world.source.child(pair, 1);
        Row crop = world.dictionary_find(farm, "crop");
        if (crop == missing || world.source.is_null(crop)) continue;
        Row closed = world.dictionary_find(crop, "closed");
        if (closed != missing && world.source.nodes[closed].tag == 't') continue;
        Row last_turn = world.dictionary_find(crop, "last_turn");
        if (last_turn != missing && !world.source.is_null(last_turn)
                && world.source.integer(last_turn) == turn) continue;
        set_integer(world, crop, "last_turn", turn);
        const std::string id(world.source.string(world.dictionary(farm, "id")));
        const uint64_t operator_id = world.source.integer(world.dictionary(farm, "operator_id"));
        auto found_actor = actor_rows.find(operator_id);
        Row operator_row = found_actor == actor_rows.end() ? missing : found_actor->second;
        const double supplied = work.farm_hours(region, world.source.string(key));
        Row history = world.dictionary_find(farm, "work_history");
        if (history == missing || world.source.is_null(history)) {
            history = world.new_dictionary();
            world.dictionary_put(farm, "work_history", history);
        }
        set_number(world, history, std::to_string(turn), supplied);
        Row history_keys = world.source.field(world.resolve(history), "insertion_keys");
        while (world.source.nodes[history_keys].count > 30)
            world.dictionary_erase(history, world.source.string(world.source.child(history_keys, 0)));
        const double area = value(world, crop, "planted_area");
        Row employer = world.dictionary_find(farm, "employer_id");
        Row producer = operator_row;
        if (employer != missing && !world.source.is_null(employer)) {
            auto employer_row = actor_rows.find(world.source.integer(employer));
            producer = employer_row == actor_rows.end() ? missing : employer_row->second;
        }
        const double productivity = crop_work_productivity(world, region, producer, phase);
        if (label != "fallow") {
            std::string field = label + "_work";
            set_number(world, crop, field, value(world, crop, field) + supplied * productivity);
        }
        if (label == "tend") {
            const double growth = value(world, crop, "growth_sum")
                + crop_yield_factor(world, water, region, producer,
                    std::string(world.source.string(world.dictionary(farm, "plot_id"))), turn)
                    * season_growth(phase);
            set_number(world, crop, "growth_sum", growth);
            set_integer(world, crop, "growth_count", value(world, crop, "growth_count") + 1);
        }
        if (label == "harvest") {
            Row potential_row = world.dictionary_find(crop, "potential");
            double potential = potential_row == missing || world.source.is_null(potential_row)
                ? -1 : world.source.numeric(potential_row);
            if (potential < 0) {
                const double growth = value(world, crop, "growth_sum") /
                    std::max(1.0, value(world, crop, "growth_count"));
                const double establishment = std::min(1.0, value(world, crop, "sow_work") / std::max(.001, area));
                const double tending = std::min(1.0, value(world, crop, "tend_work") / std::max(.001, area * 2));
                potential = area * crop_yield * growth * establishment * (.4 + .6 * tending);
                world.dictionary_put(crop, "potential", number(world, potential));
            }
            const double fraction = std::min(1.0, value(world, crop, "harvest_work") / std::max(.001, area * 1.5));
            const double before_harvested = value(world, crop, "harvested");
            const double units = std::max(0.0, potential * fraction - before_harvested);
            if (units > 0) {
                Account farm_account{missing, farm, id};
                const double created = create_food(world, region, turn, food, farm_account, units, "harvest");
                set_number(world, crop, "harvested", before_harvested + created);
                set_number(world, farm, "harvest_total", value(world, farm, "harvest_total") + created);
                reserve_seed(world, region, farm, value(world, farm, "area") * seed_per_area);
                if (operator_row != missing) {
                    Row recipient = operating_company(world, operator_row);
                    Row recipient_row = recipient == missing ? operator_row
                        : actor_rows.at(world.source.integer(world.field(recipient, "id")));
                    Account recipient_account{recipient_row, missing, std::to_string(world.actors.ids[recipient_row])};
                    transfer(world, region, turn, food, farm_account, recipient_account,
                             balance(world, farm_account, food) - reserved(world, region, farm), "harvest_withdrawal");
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
                         << ",\"harvest_work\":" << value(world, crop, "harvest_work") << "}\n";
            }
            if (phase == 7) world.dictionary_put(crop, "closed", world.source.add_boolean(true));
        }
    }
}
}
