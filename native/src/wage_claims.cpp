#include "wage_claims.hpp"
#include "funds.hpp"
#include <algorithm>
#include <charconv>

namespace coc::wage_claims {
namespace {
double number(World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = world.attribute(object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
}
double detail_number(World& world, Row row, std::string_view name, double fallback) {
    Row value = world.dictionary_find(row, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
bool key_matches_id(World& world, Row key, uint64_t id) {
    auto& source = world.source;
    if (source.nodes[key].tag == 'i' || source.nodes[key].tag == 'd')
        return source.numeric(key) == double(id);
    if (source.nodes[key].tag != 's') return false;
    const auto value = source.string(key);
    uint64_t parsed = 0;
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return error == std::errc{} && end == value.data() + value.size() && parsed == id;
}
Row ensure_map(World& world, Row object, std::string_view field) {
    Row value = world.attribute(object, field);
    if (value == missing || world.source.is_null(value)) {
        value = world.new_dictionary();
        world.set_attribute(object, field, value);
    }
    return world.resolve(value);
}
Row find_value(World& world, Row map, uint64_t id) {
    auto& source = world.source;
    Row items = source.field(world.resolve(map), "items");
    for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
        Row pair = source.child(items, i);
        if (key_matches_id(world, source.child(pair, 0), id)) return source.child(pair, 1);
    }
    return missing;
}
void set_value(World& world, Row map, uint64_t id, Row value, bool erase) {
    auto& source = world.source;
    map = world.resolve(map);
    Row items = source.field(map, "items");
    Row ordered = source.field(map, "insertion_keys");
    std::vector<Row> kept_items, kept_keys;
    bool found = false;
    for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
        Row pair = source.child(items, i);
        Row key = source.child(pair, 0);
        if (key_matches_id(world, key, id)) {
            if (!found && !erase) kept_items.push_back(source.add_collection('l', {key, value}));
            found = true;
        } else kept_items.push_back(pair);
    }
    for (uint32_t i = 0; i < source.nodes[ordered].count; ++i) {
        Row key = source.child(ordered, i);
        if (!key_matches_id(world, key, id)) kept_keys.push_back(key);
    }
    if (!found && !erase) {
        Row key = source.add_integer(int64_t(id));
        kept_items.push_back(source.add_collection('l', {key, value}));
        kept_keys.push_back(key);
    }
    source.replace_children(items, kept_items);
    source.replace_children(ordered, kept_keys);
}
void set_creditor(World& world, Row actor, uint64_t firm_id, Row firm, bool has_claim) {
    Row current = world.attribute(actor, "wage_claim_creditors");
    if (!has_claim && (current == missing || world.source.is_null(current))) return;
    Row creditors = ensure_map(world, actor, "wage_claim_creditors");
    set_value(world, creditors, firm_id, world.reference(firm), !has_claim);
}
void reduce_details(World& world, Row firm, uint64_t worker_id,
                                   double amount, std::string_view detail_field) {
    Row liabilities = world.attribute(firm, "wage_liabilities");
    if (liabilities == missing || world.source.is_null(liabilities)) {
        liabilities = world.new_list({});
        world.set_attribute(firm, "wage_liabilities", liabilities);
    }
    Row items = world.source.field(world.resolve(liabilities), "items");
    std::vector<std::pair<int64_t, Row>> matching;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row row = world.source.child(items, i);
        Row worker = world.dictionary_find(row, "worker_id");
        Row status = world.dictionary_find(row, "status");
        if (worker == missing || world.source.is_null(worker)
                || world.source.integer(worker) != worker_id) continue;
        const std::string_view state = status == missing || world.source.is_null(status)
            ? "unpaid" : world.source.string(status);
        if (state == "paid" || state == "settled" || state == "written_off"
                || state == "forgiven" || state == "cancelled" || state == "inherited") continue;
        Row turn = world.dictionary_find(row, "turn");
        matching.emplace_back(turn == missing || world.source.is_null(turn)
                                  ? 0 : world.source.integer(turn), row);
    }
    std::stable_sort(matching.begin(), matching.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    double remaining = std::max(0.0, amount);
    for (const auto& [_, row] : matching) {
        const double original = std::max(0.0, detail_number(world, row, "amount"));
        const double paid = std::max(0.0, detail_number(world, row, "paid_amount"));
        const double written = std::max(0.0, detail_number(world, row, "written_off_amount"));
        const double inherited = std::max(0.0, detail_number(world, row, "inherited_amount"));
        const double outstanding = std::max(0.0, original - paid - written - inherited);
        const double applied = std::min(remaining, outstanding);
        if (applied <= 0) continue;
        world.dictionary_put(row, detail_field,
            world.source.add_number(std::max(0.0, detail_number(world, row, detail_field)) + applied));
        const double consumed = paid + written + inherited + applied;
        const char* next_status = "partial";
        if (consumed + 1e-9 >= original) {
            const bool inherited_claim = inherited > 0 || detail_field == "inherited_amount";
            const bool written_off = written > 0 || detail_field == "written_off_amount";
            next_status = inherited_claim ? "inherited" : written_off ? "written_off" : "paid";
        }
        world.dictionary_put(row, "status", world.source.add_text(next_status));
        remaining -= applied;
        if (remaining <= 1e-9) break;
    }
    const uint32_t count = world.source.nodes[items].count;
    if (count > 500) {
        std::vector<Row> retained;
        retained.reserve(500);
        for (uint32_t i = count - 500; i < count; ++i) retained.push_back(world.source.child(items, i));
        world.source.replace_children(items, retained);
    }
}
void liquidate_firm_wage_arrears(World& world, Funds& funds, Row region, Row firm_row) {
    const Row firm = world.actors.objects.at(firm_row);
    Row claims = world.attribute(firm, "wage_arrears_by_worker");
    std::vector<std::pair<uint64_t, double>> outstanding;
    if (claims != missing && !world.source.is_null(claims)) {
        claims = world.resolve(claims);
        const Row items = world.source.field(claims, "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            const Row pair = world.source.child(items, i);
            Row key = world.source.child(pair, 0);
            uint64_t worker_id = 0;
            if (world.source.nodes[key].tag == 's') {
                const auto value = world.source.string(key);
                auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), worker_id);
                if (error != std::errc{} || end != value.data() + value.size()) continue;
            } else if (world.source.nodes[key].tag == 'i' || world.source.nodes[key].tag == 'd')
                worker_id = uint64_t(std::max(0.0, world.source.numeric(key)));
            else continue;
            const double amount = std::max(0.0, world.source.numeric(world.source.child(pair, 1)));
            if (amount > 1e-9) outstanding.emplace_back(worker_id, amount);
        }
    }
    const double payable_before = std::max(0.0, number(world, firm, "wage_arrears_balance"));
    if (outstanding.empty()) {
        Row detail = world.attribute(firm, "wage_liabilities");
        if (detail != missing && !world.source.is_null(detail)) {
            const Row items = world.source.field(world.resolve(detail), "items");
            for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
                const Row row = world.source.child(items, i);
                const Row worker = world.dictionary_find(row, "worker_id");
                const Row status = world.dictionary_find(row, "status");
                if (worker == missing || world.source.is_null(worker)) continue;
                const auto state = status == missing ? std::string_view("unpaid")
                    : world.source.string(status);
                if (state == "paid" || state == "settled" || state == "written_off"
                        || state == "forgiven" || state == "cancelled" || state == "inherited") continue;
                const auto worker_id = uint64_t(std::max<int64_t>(0, world.source.integer(worker)));
                const double amount = std::max(0.0, wage_claims::detail_number(world, row, "amount")
                    - wage_claims::detail_number(world, row, "paid_amount")
                    - wage_claims::detail_number(world, row, "written_off_amount")
                    - wage_claims::detail_number(world, row, "inherited_amount"));
                if (amount <= 1e-9) continue;
                auto found = std::find_if(outstanding.begin(), outstanding.end(),
                    [&](const auto& item) { return item.first == worker_id; });
                if (found == outstanding.end()) outstanding.emplace_back(worker_id, amount);
                else found->second += amount;
            }
        }
    }
    if (outstanding.empty()) {
        if (payable_before > 0)
            world.set_attribute(firm, "wage_arrears_balance", world.source.add_number(0));
        return;
    }
    std::sort(outstanding.begin(), outstanding.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    if (claims == missing || world.source.is_null(claims)) {
        claims = world.new_dictionary();
        world.set_attribute(firm, "wage_arrears_by_worker", claims);
    }
    Row claimants = world.attribute(firm, "wage_arrears_claimants");
    if (claimants != missing && !world.source.is_null(claimants)) claimants = world.resolve(claimants);
    const Row currency_row = world.regions.home_currency_rows[region];
    const std::string currency = currency_row == missing ? std::string{}
        : world.actors.wallet_currencies[currency_row];
    const Row institution_set = world.field(world.regions.objects[region], "_institutions");
    Row government_agent = missing, charity_agent = missing;
    if (institution_set != missing && !world.source.is_null(institution_set)) {
        const Row government = world.field(institution_set, "gov");
        const Row charity = world.field(institution_set, "charity");
        if (government != missing && !world.source.is_null(government)) {
            const Row agent = world.field(world.resolve(government), "agent");
            if (agent != missing && !world.source.is_null(agent)) government_agent = world.resolve(agent);
        }
        if (charity != missing && !world.source.is_null(charity)) {
            const Row agent = world.field(world.resolve(charity), "agent");
            if (agent != missing && !world.source.is_null(agent)) charity_agent = world.resolve(agent);
        }
    }
    const Row local_bank = world.regions.banks[region] == missing
        ? missing : world.bank_objects[world.regions.banks[region]];
    double cash = std::max(0.0, funds.cash(funds.bind(firm)));
    for (const auto& [worker_id, claim] : outstanding) {
        Row worker = world.actor_object(worker_id);
        if (worker == missing && claimants != missing) {
            Row ref = wage_claims::find_value(world, claimants, worker_id);
            if (ref != missing && !world.source.is_null(ref)) worker = world.resolve(ref);
        }
        const Row worker_row = worker == missing ? missing : world.actor_row(worker);
        const bool alive = worker != missing && world.flag(worker, "alive");
        const double paid = alive ? std::min(claim, cash) : 0;
        if (paid > 0) {
            const bool local_institution = worker == government_agent || worker == charity_agent;
            const bool local_worker = (worker_row != missing && world.actors.regions[worker_row] == region)
                || local_institution;
            Row worker_bank = world.attribute(worker, "_bank_ref");
            worker_bank = worker_bank == missing || world.source.is_null(worker_bank)
                ? missing : world.resolve(worker_bank);
            const bool wallet_payment = !currency.empty()
                && (!local_worker || worker_bank != local_bank);
            funds.change(funds.bind(firm), -paid);
            if (wallet_payment && worker_row != missing)
                world.set_wallet_balance(worker, currency, world.wallet_balance(worker, currency) + paid);
            else funds.change(funds.bind(worker), paid);
            cash -= paid;
            wage_claims::reduce_details(world, firm, worker_id, paid, "paid_amount");
        }
        const double written_off = claim - paid;
        if (written_off > 1e-9)
            wage_claims::reduce_details(world, firm, worker_id, written_off, "written_off_amount");
        if (claims != missing)
            wage_claims::set_value(world, claims, worker_id, missing, true);
        if (claimants != missing)
            wage_claims::set_value(world, claimants, worker_id, missing, true);
        if (worker != missing) wage_claims::set_creditor(world, worker, world.actors.ids[firm_row], firm, false);
    }
    if (payable_before > 0) world.set_attribute(firm, "wage_arrears_balance", world.source.add_number(0));
}

}
