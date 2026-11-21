#include "trade_market_sales.hpp"
#include "core_histories.hpp"
#include <array>
#include <cmath>

namespace coc {
namespace {
Row field_value(const World& world, Row object, std::string_view key) {
    if (object == missing || world.source.is_null(object)) return missing;
    object = world.resolve(object);
    Row fields = world.source.find(object, "fields");
    if (fields != missing) {
        Row value = world.source.find(fields, key);
        if (value != missing) return value;
        Row extras = world.source.find(fields, "_extra_attrs");
        return extras == missing || world.source.is_null(extras) ? missing : world.dictionary_find(extras, key);
    }
    Row type = world.source.find(object, "type");
    return type != missing && world.source.string(type) == "builtins.dict" ?
        world.dictionary_find(object, key) : missing;
}
Row sequence(const World& world, Row value) {
    if (value == missing || world.source.is_null(value)) return missing;
    value = world.resolve(value);
    return world.source.nodes[value].tag == 'l' ? value : world.source.field(value, "items");
}
std::string_view text(const World& world, Row value) {
    return value == missing || world.source.is_null(value) ? std::string_view{} : world.source.string(value);
}
double number(const World& world, Row object, std::string_view name, double fallback = 0) {
    Row value = field_value(world, object, name);
    return value == missing || world.source.is_null(value) ? fallback : world.source.numeric(value);
}
}

TradeMarketSales::TradeMarketSales(const World& world) {
    for (Row i = 0; i < world.regions.objects.size(); ++i) {
        Row region = world.regions.objects[i];
        region_index.emplace(region, i);
        region_by_name.emplace(std::string(text(world, world.attribute(region, "name"))), i);
    }
}

void TradeMarketSales::record(Row destination, std::string_view source, uint32_t good,
                              int64_t quantity, double value) {
    if (quantity <= 0 || value < 0) return;
    auto dest = region_index.find(destination);
    auto origin = region_by_name.find(std::string(source));
    if (dest == region_index.end() || origin == region_by_name.end()) return;
    sales.push_back({dest->second, origin->second, good, quantity, value});
}

void TradeMarketSales::seal(World& world, CoreHistories& histories) {
    constexpr size_t tracked_goods = 3;
    std::array<uint32_t, tracked_goods> goods{};
    constexpr std::array<std::string_view, tracked_goods> names{"food", "wood", "furniture"};
    Row schema = world.source.field(world.source.root, "goods");
    for (uint32_t i = 0; i < world.source.nodes[schema].count; ++i) {
        Row entry = world.source.child(schema, i);
        auto name = world.source.string(world.source.field(entry, "name"));
        for (size_t slot = 0; slot < names.size(); ++slot)
            if (name == names[slot]) goods[slot] = world.source.integer(world.source.field(entry, "value"));
    }
    using Quantities = std::array<int64_t, tracked_goods>;
    using Values = std::array<double, tracked_goods>;
    struct PairSales { Quantities quantities{}; Values values{}; };
    std::vector<std::unordered_map<Row, PairSales>> sales_by_source(world.regions.objects.size());
    std::vector<double> import_value(world.regions.objects.size());
    for (const Sale& sale : sales) {
        size_t slot = tracked_goods;
        for (size_t i = 0; i < tracked_goods; ++i) if (goods[i] == sale.good) { slot = i; break; }
        if (slot == tracked_goods) continue;
        auto& pair = sales_by_source[sale.source][sale.destination];
        pair.quantities[slot] += sale.quantity;
        pair.values[slot] += sale.value;
        import_value[sale.destination] += sale.value;
    }

    std::vector<double> export_value(world.regions.objects.size());
    for (size_t source_index = 0; source_index < world.regions.objects.size(); ++source_index) {
        Row source = world.regions.objects[source_index];
        Row neighbors = sequence(world, field_value(world, source, "neighbors"));
        if (neighbors == missing) continue;
        for (uint32_t i = 0; i < world.source.nodes[neighbors].count; ++i) {
            Row pair = world.source.child(neighbors, i);
            Row destination = world.resolve(world.source.child(pair, 1));
            auto dest = region_index.find(destination);
            if (dest == region_index.end()) continue;
            auto sale_pair = sales_by_source[source_index].find(dest->second);
            const PairSales* pair_sales = sale_pair == sales_by_source[source_index].end() ? nullptr : &sale_pair->second;
            for (size_t slot = 0; slot < tracked_goods; ++slot)
                histories.record_trade_pair(world, source, destination, names[slot],
                    pair_sales ? pair_sales->quantities[slot] : 0,
                    pair_sales ? pair_sales->values[slot] : 0);
            Row source_currency = field_value(world, source, "home_currency");
            Row destination_currency = field_value(world, destination, "home_currency");
            double rate = 1;
            if (source_currency != missing && destination_currency != missing &&
                !world.source.is_null(source_currency) && !world.source.is_null(destination_currency) &&
                world.source.string(source_currency) != world.source.string(destination_currency)) {
                Row desks = field_value(world, source, "forex_desks");
                Row destination_name = world.attribute(destination, "name");
                Row desk = desks == missing ? missing :
                    world.dictionary_find(desks, text(world, destination_name));
                if (desk == missing) desk = field_value(world, source, "forex");
                if (desk != missing && !world.source.is_null(desk))
                    rate = number(world, desk, "mid", 1) * (1 - number(world, desk, "spread", .02) / 2);
            }
            for (size_t slot = 0; slot < tracked_goods; ++slot)
                export_value[source_index] += (pair_sales ? pair_sales->values[slot] : 0) * rate;
        }
    }
    for (size_t i = 0; i < world.regions.objects.size(); ++i) {
        histories.set_trade_values(static_cast<Row>(i), export_value[i], import_value[i]);
        Row region = world.regions.objects[i];
        Row balance = field_value(world, region, "cumulative_trade_balance");
        double old = balance == missing || world.source.is_null(balance) ? 0 : world.source.numeric(balance);
        world.set_attribute(region, "cumulative_trade_balance",
            world.source.add_number(old + export_value[i] - import_value[i]));
    }
    sales.clear();
}
}
