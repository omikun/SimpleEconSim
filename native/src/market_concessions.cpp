#include "market_concessions.hpp"
#include "funds.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace coc {
namespace {
Row list_items(const World& world, Row list) {
    return list == missing || world.source.is_null(list) ? missing :
        world.source.field(world.resolve(list), "items");
}

Row table(const World& world, Row tile, std::string_view key) {
    return list_items(world, world.attribute(tile, key));
}

Row ensure_table(World& world, Row tile, std::string_view key) {
    Row existing = table(world, tile, key);
    if (existing != missing) return existing;
    Row list = world.new_list({});
    world.set_attribute(tile, key, list);
    return list_items(world, list);
}

std::string_view label(const World& world, Row row) {
    return row == missing || world.source.is_null(row) ? std::string_view{} : world.source.string(row);
}

std::string_view text_field(const World& world, Row row, std::string_view key) {
    return label(world, world.dictionary_find(row, key));
}

double number(const World& world, Row row, double fallback = 0) {
    return row == missing || world.source.is_null(row) ? fallback : world.source.numeric(row);
}

double value(const World& world, Row row, std::string_view key, double fallback = 0) {
    return number(world, world.dictionary_find(row, key), fallback);
}

bool earlier(const World& world, Row a, Row b) {
    Row left = world.dictionary(a, "id"), right = world.dictionary(b, "id");
    if (world.source.nodes[left].tag == 's') return label(world, left) < label(world, right);
    return world.source.integer(left) < world.source.integer(right);
}

Row active_charter(const World& world, Row tile, uint32_t commodity, uint64_t turn,
                  std::string_view required_type = {}) {
    Row rows = table(world, tile, "market_charters");
    if (rows == missing) return missing;
    Row chosen = missing;
    for (uint32_t i = 0; i < world.source.nodes[rows].count; ++i) {
        Row charter = world.source.child(rows, i);
        if (text_field(world, charter, "status") != "active" ||
            (!required_type.empty() && text_field(world, charter, "type") != required_type) ||
            value(world, charter, "good", -1) != commodity ||
            value(world, charter, "start_turn") > turn || value(world, charter, "expiry_turn") <= turn)
            continue;
        if (chosen == missing || earlier(world, charter, chosen)) chosen = charter;
    }
    return chosen;
}

double leakage(const World& world, Row charter) {
    return 1 - std::clamp(value(world, charter, "enforcement", .65), 0.0, 1.0);
}

void add_opposition(World& world, Row charter, double suppressed) {
    double opposition = value(world, charter, "opposition") + std::max(1.0, suppressed / 3);
    world.dictionary_put(charter, "opposition", world.source.add_number(opposition));
}

std::string_view commodity_name(const World& world, Row token) {
    if (token == missing || world.source.is_null(token)) return {};
    return label(world, world.source.find(world.resolve(token), "name"));
}

Row recipe(const World& world, Row tile, std::string_view good) {
    Row recipes = table(world, tile, "recipes");
    for (uint32_t i = 0; i < world.source.nodes[recipes].count; ++i) {
        Row pair = world.source.child(recipes, i);
        if (commodity_name(world, world.source.child(pair, 0)) == good) return world.source.child(pair, 1);
    }
    return missing;
}

std::string_view name_from_id(const World& world, uint32_t good) {
    Row catalog = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[catalog].count; ++i) {
        Row entry = world.source.child(catalog, i);
        if (world.source.integer(world.source.field(entry, "value")) == good)
            return commodity_name(world, entry);
    }
    return {};
}

void append_decision(World& world, Row tile, Row event, bool cap_history) {
    Row events = ensure_table(world, tile, "concession_events");
    world.source.append_child(events, event);
    if (cap_history) while (world.source.nodes[events].count > 500) world.source.drop_first_child(events);
}

Row enact_charter(World& world, Row tile, Row petition, uint64_t turn) {
    auto& source = world.source;
    std::vector<std::pair<Row, Row>> entries;
    for (auto key : {"id", "good", "type", "sponsor_id", "term_turns"})
        entries.emplace_back(source.add_text(key), world.dictionary(petition, key));
    Row charter = world.new_dictionary(entries);
    world.dictionary_put(charter, "start_turn", source.add_integer(turn));
    world.dictionary_put(charter, "expiry_turn", source.add_integer(turn + source.integer(world.dictionary(petition, "term_turns"))));
    world.dictionary_put(charter, "enforcement",
        source.add_number(std::clamp(number(world, world.attribute(tile, "concession_enforcement"), .65), 0.0, 1.0)));
    world.dictionary_put(charter, "status", source.add_text("active"));
    Row charters = ensure_table(world, tile, "market_charters");
    source.append_child(charters, charter);
    return charter;
}

void review_petition(World& world, Funds& funds, Row region, Row petition, uint64_t turn) {
    Row tile = world.regions.objects[region];
    auto& source = world.source;
    if (text_field(world, petition, "status") != "proposed" || value(world, petition, "decision_turn") > turn)
        return;
    Row needs_review = world.dictionary_find(petition, "player_review");
    auto player_decision = text_field(world, petition, "player_decision");
    if (needs_review != missing && source.nodes[needs_review].tag == 't' && player_decision.empty()) {
        world.dictionary_put(petition, "status", source.add_text("expired"));
        return;
    }
    bool player = !player_decision.empty(), approve = player_decision == "approve";
    Row commodity = world.dictionary(petition, "good");
    auto good = name_from_id(world, source.integer(commodity));
    auto sponsor_id = source.integer(world.dictionary(petition, "sponsor_id"));
    Row sponsor = missing;
    int suppliers = 0;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        Row object = world.actors.objects[actor];
        if (world.actors.ids[actor] == sponsor_id) sponsor = object;
        if (world.actors.alive[actor] && !world.flag(object, "is_corporation") &&
            world.actor_output_name(actor) == good && !good.empty()) ++suppliers;
    }
    Row institutions = world.field(tile, "_institutions"), gov = world.field(institutions, "gov");
    bool government = !source.is_null(gov);
    double cash = government ? funds.cash(funds.bind(world.field(gov, "agent"))) : 0;
    double legitimacy = number(world, world.attribute(tile, "government_legitimacy"), .5);
    double food_pressure = std::max(0.0, number(world, world.attribute(tile, "unrest_level")));
    Row sponsor_slot = sponsor == missing ? missing : world.actor_row(sponsor);
    double jobs = sponsor_slot == missing ? 0 : world.employee_count(sponsor_slot);
    Row quote = recipe(world, tile, good);
    double food_cost = good == "food" && quote != missing ? std::max(0.0, value(world, quote, "price") - 1.25) : 0;
    double strategic = good == "food" || good == "iron" || good == "coal" ? .15 : .05;
    double fiscal = government && cash >= value(world, petition, "fee") ? .15 : -.10;
    double score = .30 * legitimacy + .05 * std::min(1.0, jobs / 10) + strategic + fiscal
                 - .12 * std::max(0, suppliers - 2) - .25 * food_cost - .30 * food_pressure;
    if (!player)
        approve = government && sponsor != missing && cash >= 0 && legitimacy >= .35 && suppliers <= 8
               && (good != "food" || food_pressure < .75) && score >= .15;

    Row status = source.add_text(approve ? "enacted" : "rejected");
    world.dictionary_put(petition, "status", status);
    Row charter = approve ? enact_charter(world, tile, petition, turn) : source.add_null();
    char rounded[48];
    std::snprintf(rounded, sizeof(rounded), "%.4f", score);
    auto event = world.new_dictionary({
        {source.add_text("turn"), source.add_integer(turn)},
        {source.add_text("petition_id"), world.dictionary(petition, "id")},
        {source.add_text("status"), status},
        {source.add_text("good"), commodity},
        {source.add_text("type"), world.dictionary(petition, "type")},
        {source.add_text("sponsor_id"), world.dictionary(petition, "sponsor_id")},
        {source.add_text("supplier_count"), source.add_integer(suppliers)},
        {source.add_text("legitimacy"), source.add_number(legitimacy)},
        {source.add_text("food_pressure"), source.add_number(food_pressure)},
        {source.add_text("public_interest_score"), source.add_number(std::strtod(rounded, nullptr))},
        {source.add_text("decision_basis"), source.add_text(player ? "player" : "government_ai")},
        {source.add_text("term_turns"), world.dictionary(petition, "term_turns")},
        {source.add_text("charter"), charter},
    });
    append_decision(world, tile, event, true);
}
}

void decide_market_concessions(World& world, Funds& funds, Row region, uint64_t turn) {
    Row tile = world.regions.objects[region];
    auto& source = world.source;
    Row petitions = table(world, tile, "concession_petitions");
    if (petitions != missing && source.nodes[petitions].count) {
        std::vector<Row> ordered;
        for (uint32_t i = 0; i < source.nodes[petitions].count; ++i) ordered.push_back(source.child(petitions, i));
        std::stable_sort(ordered.begin(), ordered.end(), [&](Row a, Row b) { return earlier(world, a, b); });
        for (Row petition : ordered) review_petition(world, funds, region, petition, turn);
    }
    Row charters = table(world, tile, "market_charters");
    if (charters == missing) return;
    double unrest = number(world, world.attribute(tile, "unrest_level"));
    for (uint32_t i = 0; i < source.nodes[charters].count; ++i) {
        Row charter = source.child(charters, i);
        if (text_field(world, charter, "status") != "active") continue;
        double opposition = value(world, charter, "opposition");
        bool expired = value(world, charter, "expiry_turn") <= turn;
        if (!expired && opposition < 18 && unrest < .95) continue;
        Row status = source.add_text(expired ? "expired" : "repealed");
        world.dictionary_put(charter, "status", status);
        Row event = world.new_dictionary({
            {source.add_text("turn"), source.add_integer(turn)},
            {source.add_text("charter_id"), world.dictionary(charter, "id")},
            {source.add_text("status"), status},
            {source.add_text("reason"), source.add_text(expired ? "term_expired" : "opposition_or_unrest")},
            {source.add_text("opposition"), source.add_number(opposition)},
            {source.add_text("unrest"), source.add_number(unrest)},
            {source.add_text("good"), world.dictionary(charter, "good")},
            {source.add_text("type"), world.dictionary(charter, "type")},
        });
        append_decision(world, tile, event, false);
    }
}

int64_t filter_market_bids(World& world, Row region, uint32_t commodity, double price, uint64_t turn,
                           std::vector<MarketBuyOrder>& bids) {
    if (bids.empty()) return 0;
    Row tile = world.regions.objects[region];
    Row charter = active_charter(world, tile, commodity, turn);
    if (charter == missing) return 0;
    auto type = text_field(world, charter, "type");
    bool exclusive = type == "exclusive_buying";
    if (!exclusive && type != "exclusive_processing") return 0;
    auto sponsor = world.source.integer(world.dictionary(charter, "sponsor_id"));
    auto good = std::string(name_from_id(world, commodity));
    double fraction = leakage(world, charter);
    int64_t suppressed = 0;
    bool excluded = false;
    for (auto& bid : bids) {
        if (bid.actor_id == sponsor) continue;
        Row buyer = world.actors.objects[bid.actor];
        if (!exclusive) {
            if (!world.flag(buyer, "is_corporation")) continue;
            Row output = recipe(world, tile, world.actor_output_name(bid.actor));
            if (output == missing || commodity_name(world, world.dictionary_find(output, "input")) != good)
                continue;
        }
        excluded = true;
        int64_t eligible = static_cast<int64_t>(bid.quantity * fraction);
        int64_t released = bid.quantity - eligible;
        suppressed += released;
        bid.quantity = eligible;
        if (released) {
            const double cash = world.actor_remaining_cash(bid.actor, world.actors.cash[bid.actor]);
            world.set_attribute(buyer, "remainingCash", world.source.add_number(
                cash + released * std::max(0.0, price)));
        }
    }
    if (excluded) add_opposition(world, charter, suppressed);
    bids.erase(std::remove_if(bids.begin(), bids.end(), [](const auto& bid) { return bid.quantity == 0; }), bids.end());
    return suppressed;
}

int64_t charter_export_quantity(World& world, Row region, Row trader, uint32_t commodity,
                               int64_t quantity, uint64_t turn) {
    Row charter = active_charter(world, region, commodity, turn, "exclusive_route");
    if (charter == missing) return quantity;
    auto sponsor = world.source.integer(world.dictionary(charter, "sponsor_id"));
    if (world.source.integer(world.field(trader, "id")) == sponsor) return quantity;
    Row owner = world.attribute(trader, "owner");
    if (owner != missing && !world.source.is_null(owner) && world.source.integer(world.field(owner, "id")) == sponsor)
        return quantity;
    int64_t eligible = static_cast<int64_t>(quantity * leakage(world, charter));
    add_opposition(world, charter, quantity - eligible);
    return eligible;
}
}
