#include "world_market_price.hpp"
#include "ordered_arithmetic.hpp"
#include <algorithm>
#include <stdexcept>

namespace coc {
namespace {
Row enum_value(const World& world, Row dict, std::string_view name, Row* key = nullptr) {
    if (dict == missing || world.source.is_null(dict)) return missing;
    Row items = world.source.field(world.resolve(dict), "items");
    for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
        Row pair = world.source.child(items, i), entry = world.source.child(pair, 0);
        if (world.source.nodes[entry].tag != 'o') continue;
        Row entry_name = world.source.find(entry, "name");
        if (entry_name != missing && world.source.string(entry_name) == name) {
            if (key) *key = entry;
            return world.source.child(pair, 1);
        }
    }
    return missing;
}
double dict_number(const World& world, Row dictionary, std::string_view key, double fallback) {
    Row cell = world.dictionary_find(dictionary, key);
    return cell == missing || world.source.is_null(cell) ? fallback : world.source.numeric(cell);
}
double attr_number(const World& world, Row object, std::string_view key, double fallback) {
    Row cell = world.attribute(object, key);
    return cell == missing || world.source.is_null(cell) ? fallback : world.source.numeric(cell);
}
}
WorldMarketPrice::WorldMarketPrice(World& state, Row row, std::string_view name)
    : world(state), region(row), recipe(missing), good_key(missing), reference_cell(missing),
      displayed_cell(missing), observation_book(missing), observation_list(missing), good_name(name) {
    Row tile = world.regions.objects.at(region);
    reference_cell = enum_value(world, world.field(tile, "_price_ref"), name);
    good = world.commodity_id(name);
    if (good == missing) throw std::runtime_error("Missing market commodity");
    recipe = world.region_recipe(region, good);
    good_key = world.region_recipe_key(region, good);
    if (recipe == missing || good_key == missing) throw std::runtime_error("Missing market price recipe");
    displayed_cell = world.dictionary(recipe, "price");
    displayed_value = world.source.numeric(displayed_cell);
    reference_value = reference_cell == missing ? displayed_value : world.source.numeric(reference_cell);
    maximum = dict_number(world, recipe, "maxinv", 10);
    input_units = dict_number(world, recipe, "numInput", 0);
    output_units = dict_number(world, recipe, "production", 0);
    Row input = world.dictionary_find(recipe, "input");
    if (input != missing && !world.source.is_null(input)) input_name = world.source.string(world.source.field(input, "name"));
    half_life = attr_number(world, tile, "price_observation_half_life", 3);
    window = static_cast<int64_t>(attr_number(world, tile, "price_observation_window", 12));
    observation_book = world.attribute(tile, "_paid_price_observations");
    observation_list = enum_value(world, observation_book, name);
    if (observation_list != missing) {
        Row items = world.source.field(world.resolve(observation_list), "items");
        for (uint32_t i = 0; i < world.source.nodes[items].count; ++i) {
            Row object = world.source.child(items, i);
            samples.push_back({{int64_t(world.source.numeric(world.dictionary(object, "turn"))),
                                world.source.numeric(world.dictionary(object, "quantity")),
                                world.source.numeric(world.dictionary(object, "paid"))}, object});
        }
    }
}
double WorldMarketPrice::input_price() const {
    if (input_units <= 0 || output_units <= 0 || input_name.empty()) return 0;
    Row input_recipe = world.region_recipe(region, world.commodity_id(input_name));
    if (input_recipe == missing) throw std::runtime_error("Missing market input price");
    return world.source.numeric(world.dictionary(input_recipe, "price"));
}
void WorldMarketPrice::record(int64_t turn, double units, double paid) {
    if (units <= 0) return;
    auto length = std::max<int64_t>(1, window);
    samples.erase(std::remove_if(samples.begin(), samples.end(), [&](const auto& row) {
        return turn - row.price.turn < 0 || turn - row.price.turn >= length;
    }), samples.end());
    if (!samples.empty() && samples.back().price.turn == turn) {
        samples.back().price.units += units; samples.back().price.paid += paid;
    } else samples.push_back({{turn, units, paid}, missing});
    dirty_samples = true;
}
double WorldMarketPrice::update(int64_t turn, double demand_ratio, double max_affordable_bid) {
    if (reference_cell == missing) throw std::runtime_error("Missing internal reference for market price update");
    OrderedArithmetic inventory;
    uint64_t producers = 0;
    for (Row position = world.regions.actor_offsets[region]; position < world.regions.actor_offsets[region + 1]; ++position) {
        Row actor = world.regions.actor_roster[position];
        if (world.actor_output(actor) != good || world.actors.role_flags[actor] & TraderRole) continue;
        inventory.add(world.actors.inventory[world.actors.inventory_offsets[actor] + good], true);
        ++producers;
    }
    PriceInputs input{};
    input.reference = reference_value; input.demand_ratio = demand_ratio;
    input.max_inventory = maximum; input.average_inventory = producers ? inventory.value() / producers : 0;
    input.input_units = input_units; input.input_price = input_price(); input.output_units = output_units;
    input.half_life = half_life; input.turn = turn; input.window = window;
    input.max_affordable_bid = max_affordable_bid;
    input.low_floor = world.flag(world.regions.objects[region], "era1_2_tech_enabled");
    if (input.low_floor) {
        input.cpi_scale = world.region_cpi(region);
    } else {
        Row bank_row = world.regions.banks[region];
        if (bank_row != missing && bank_row < world.bank_objects.size()) {
            Row bank_obj = world.bank_objects[bank_row];
            Row bpi_n = world.attribute(bank_obj, "base_price_index");
            Row ppi_n = world.attribute(bank_obj, "prev_price_index");
            double bpi = (bpi_n != missing && !world.source.is_null(bpi_n)) ? world.source.numeric(bpi_n) : 0.0;
            double ppi = (ppi_n != missing && !world.source.is_null(ppi_n)) ? world.source.numeric(ppi_n) : 0.0;
            if (bpi > 0.0 && ppi > 0.0) input.cpi_scale = ppi / bpi;
        }
    }
    for (const auto& sample : samples) input.observations.push_back(sample.price);
    reference_value = displayed_value = update_market_reference(input);
    world.source.set_number(reference_cell, reference_value);
    world.source.set_number(displayed_cell, displayed_value);
    dirty_price = true;
    return reference_value;
}
double WorldMarketPrice::decay() {
    const bool low_floor = world.flag(world.regions.objects[region], "era1_2_tech_enabled");
    displayed_value = decay_market_price(displayed_value, input_units, input_price(), output_units, false, low_floor);
    reference_value = displayed_value;
    if (reference_cell != missing) world.source.set_number(reference_cell, reference_value);
    world.source.set_number(displayed_cell, displayed_value);
    dirty_price = true;
    return displayed_value;
}
void WorldMarketPrice::save() {
    if (dirty_price) {
        if (reference_cell != missing) world.source.set_number(reference_cell, reference_value);
        world.source.set_number(displayed_cell, displayed_value);
        dirty_price = false;
    }
    if (!dirty_samples) return;
    // Other commodity bindings may have created the shared book since this
    // instance was constructed. Preserve their observations when saving.
    if (observation_book == missing)
        observation_book = world.attribute(world.regions.objects[region], "_paid_price_observations");
    if (observation_book != missing && observation_list == missing)
        observation_list = enum_value(world, observation_book, good_name);
    std::vector<Row> entries;
    for (auto& sample : samples) {
        if (sample.object == missing) {
            sample.object = world.new_dictionary();
            world.dictionary_put(sample.object, "turn", world.source.add_integer(sample.price.turn));
            world.dictionary_put(sample.object, "quantity", world.source.add_number(sample.price.units));
            world.dictionary_put(sample.object, "paid", world.source.add_number(sample.price.paid));
        } else {
            world.dictionary_put(sample.object, "quantity", world.source.add_number(sample.price.units));
            world.dictionary_put(sample.object, "paid", world.source.add_number(sample.price.paid));
        }
        entries.push_back(sample.object);
    }
    if (observation_book == missing) {
        observation_book = world.new_dictionary();
        world.set_attribute(world.regions.objects[region], "_paid_price_observations", observation_book);
    }
    if (observation_list == missing) {
        observation_list = world.new_list(entries);
        Row book = world.resolve(observation_book), items = world.source.field(book, "items"), keys = world.source.field(book, "insertion_keys");
        world.source.append_child(items, world.source.add_collection('l', {good_key, observation_list}));
        world.source.append_child(keys, good_key);
    } else world.source.replace_children(world.source.field(world.resolve(observation_list), "items"), entries);
    dirty_samples = false;
}
}
