#include "household_migration.hpp"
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
    world.set_wallet_balance(actor, currency, world.wallet_balance(actor, currency) + cash);
    world.set_actor_cash(actor, 0);
}

void decash(World& world, Row actor, std::string_view currency) {
    if (currency.empty()) return;
    const double balance = world.wallet_balance(actor, currency);
    if (balance <= 0) return;
    world.set_wallet_balance(actor, currency, 0);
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
        world.set_attribute(person, "homestead_since", world.source.add_integer(int64_t(turn)));
        world.set_attribute(person, "last_forage_turn", world.source.add_integer(int64_t(turn)));
        world.set_attribute(person, "home_currency", world.source.add_null());
        world.set_attribute(person, "_bank_ref", world.source.add_null());
    } else {
        world.set_attribute(person, "is_homesteader", world.source.add_boolean(false));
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
}
