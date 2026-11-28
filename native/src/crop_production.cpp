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
                                  Row region, uint64_t turn) {
    std::string context = "region object";
    try {
    Row tile = world.regions.objects[region];
    context = "farm entries";
    const uint32_t phase = crop_phase(world, region, turn);
    const uint64_t offset = world.regions.seasonal_phase_offset[region];
    const uint64_t epoch = (turn + offset) / 10;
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
    const bool sowing = phase < sow_end;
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
        double desired = std::max(0.0, share * 11 - stock_at_harvest);
        double factor = crop_yield_factor(world, water, region,
                    item.company == missing ? item.actor : actor_rows.at(world.source.integer(world.field(item.company, "id"))),
                    item.plot, turn);
        double planned_area = std::min(item.area, desired / std::max(.001, yield_per_area * std::max(.001, factor) - seed_per_area));
        world.set_farm_planting_plan(item.record, turn, planned_area, share, stock_at_harvest);

        release_seed(world, region, item.record);
        const double seed_need = planned_area * seed_per_area;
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
        const double planted = std::min(planned_area, world.farms.food_milli[item.record] / 1000.0 / seed_per_area);
        if (planted <= 0) continue;
        const double seed_used = consume_food(world, region, turn, food, farm_account,
                                              planted * seed_per_area, "seed_use");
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
        const double productivity = crop_work_productivity(world, region, producer, phase);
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
            double potential = world.farms.crop_potential[record];
            if (potential < 0) {
                const double growth = world.farms.crop_growth_sum[record] /
                    std::max(1.0, double(world.farms.crop_growth_counts[record]));
                const double establishment = std::min(1.0, world.farms.crop_sow_work[record] / std::max(.001, area));
                const double tending_ratio = world.farms.crop_tend_work[record] / std::max(.001, area * 2);
                const double tending = std::min(1.0, tending_ratio);
                const double intensive_bonus = std::min(0.20, 0.15 * std::log1p(std::max(0.0, tending_ratio - 1.0)));
                potential = area * crop_yield * growth * establishment * (.65 + .35 * tending + intensive_bonus);
                world.set_crop_number(record, "potential", potential);
            }
            const double fraction = std::min(1.0, world.farms.crop_harvest_work[record] / std::max(.001, area * 1.5));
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
}
}
