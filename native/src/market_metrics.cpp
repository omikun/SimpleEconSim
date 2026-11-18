#include "market_metrics.hpp"
#include <cmath>
#include <string>

namespace coc {
namespace {
void put_string(World& world, Row dictionary, std::string_view key, Row value) {
    Row items = world.source.field(world.resolve(dictionary), "items");
    std::vector<Row> rows;
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row entry = world.source.child(items, i), candidate = world.source.child(entry, 0);
        if (world.source.nodes[candidate].tag == 's' && world.source.string(candidate) == key) {
            world.source.edges[world.source.nodes[entry].start + 1] = value;
            return;
        }
        rows.push_back(entry);
    }
    Row name = world.source.add_text(key);
    rows.push_back(world.source.add_collection('l', {name, value}));
    world.source.replace_children(items, rows);
    Row keys = world.source.field(world.resolve(dictionary), "insertion_keys");
    if (keys != missing) {
        std::vector<Row> ordered;
        for (uint32_t i = 0; i < world.source.nodes[keys].count; ++i) ordered.push_back(world.source.child(keys, i));
        ordered.push_back(name);
        world.source.replace_children(keys, ordered);
    }
}
Row good_list(World& world, Row region, std::string_view field, std::string_view good) {
    Row tile = world.regions.objects[region], dictionary = world.attribute(tile, field);
    if (dictionary == missing || world.source.is_null(dictionary)) {
        dictionary = world.new_dictionary();
        world.set_attribute(tile, field, dictionary);
    }
    Row items = world.source.field(world.resolve(dictionary), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row pair = world.source.child(items, i), key = world.source.child(pair, 0);
        if (world.source.nodes[key].tag == 's' && world.source.string(key) == good)
            return world.source.field(world.resolve(world.source.child(pair, 1)), "items");
        if (world.source.nodes[key].tag == 'o') {
            Row name = world.source.find(key, "name");
            if (name != missing && world.source.string(name) == good)
                return world.source.field(world.resolve(world.source.child(pair, 1)), "items");
        }
    }
    Row list = world.new_list({});
    put_string(world, dictionary, good, list);
    return world.source.field(world.resolve(list), "items");
}
void append_integer(World& world, Row list, int64_t value) {
    world.source.append_child(list, world.source.add_integer(value));
}
}
void record_market_metrics(World& world, Row region, std::string_view good, uint64_t turn,
                           int64_t bids, int64_t asks, double sold, double paid,
                           MarketSamples samples, int64_t priced_units) {
    double ratio = asks > 0 ? double(bids) / asks : bids > 0 ? 5.0 : 1.0;
    append_integer(world, good_list(world, region, "demand_log", good), bids);
    append_integer(world, good_list(world, region, "supply_log", good), asks);
    Row ratios = good_list(world, region, "demand_ratio_log", good);
    world.source.append_child(ratios, world.source.add_number(ratio));
    if (samples != MarketSamples::None) {
        Row list = good_list(world, region, "sold_log", good);
        if (std::trunc(sold) == sold) append_integer(world, list, sold);
        else world.source.append_child(list, world.source.add_number(sold));
    }
    if (samples == MarketSamples::VolumeAndPrice) {
        double units = priced_units < 0 ? sold : priced_units;
        double realized = units > 0 ? paid / units : paid;
        Row prices = good_list(world, region, "_trade_prices", good);
        world.source.append_child(prices, world.source.add_number(realized));
    }
    record_market_chart_ratio(world, region, good, turn, ratio);
}

void record_market_chart_ratio(World& world, Row region, std::string_view good, uint64_t turn, double ratio) {
    Row charts = world.attribute(world.regions.objects[region], "market_demand_ratio_chart_log");
    if (charts == missing || world.source.is_null(charts)) {
        charts = world.new_dictionary();
        world.set_attribute(world.regions.objects[region], "market_demand_ratio_chart_log", charts);
    }
    Row chart = missing;
    Row items = world.source.field(world.resolve(charts), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row pair = world.source.child(items, i), key = world.source.child(pair, 0);
        Row name = world.source.nodes[key].tag == 'o' ? world.source.find(key, "name") : missing;
        if ((world.source.nodes[key].tag == 's' && world.source.string(key) == good) ||
            (name != missing && world.source.string(name) == good)) {
            chart = world.source.child(pair, 1); break;
        }
    }
    if (chart == missing) {
        chart = world.new_list({});
        put_string(world, charts, good, chart);
    }
    Row point = world.new_dictionary();
    world.dictionary_put(point, "turn", world.source.add_integer(turn));
    world.dictionary_put(point, "value", world.source.add_number(ratio));
    world.dictionary_put(point, "event_id", world.source.add_null());
    Row chart_items = world.source.field(world.resolve(chart), "items");
    if (world.source.nodes[chart_items].count &&
        world.source.integer(world.dictionary(world.source.child(chart_items,
          world.source.nodes[chart_items].count - 1), "turn")) == turn) {
        Row last = world.source.child(chart_items, world.source.nodes[chart_items].count - 1);
        for (auto key : {"turn", "value", "event_id"})
            world.dictionary_put(last, key, world.dictionary(point, key));
    } else world.source.append_child(chart_items, point);
    while (world.source.nodes[chart_items].count > 50) world.source.drop_first_child(chart_items);
}
}
