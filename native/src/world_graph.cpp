#include "world.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <stdexcept>

namespace coc {
namespace {
uint8_t role_for_name(std::string_view name) {
    if (name == "is_corporation") return CorporationRole;
    if (name == "is_government") return GovernmentRole;
    if (name == "is_trader") return TraderRole;
    if (name == "is_lord") return LordRole;
    if (name == "is_native_child") return NativeChildRole;
    return 0;
}
uint8_t dirty_for_name(std::string_view name) {
    if (name == "alive") return 1 << 5;
    if (name == "employer") return 1 << 6;
    const auto role = role_for_name(name);
    switch (role) {
    case CorporationRole: return 1 << 0;
    case GovernmentRole: return 1 << 1;
    case TraderRole: return 1 << 2;
    case LordRole: return 1 << 3;
    case NativeChildRole: return 1 << 4;
    default: return 0;
    }
}
bool boolean_value(const Snapshot& source, Row value) {
    const auto& node = source.nodes.at(value);
    if (node.tag == 'n' || node.tag == 'f') return false;
    if (node.tag == 't') return true;
    if (node.tag == 's') return !source.string(value).empty();
    if (node.tag == 'i' || node.tag == 'd') return source.numeric(value) != 0;
    throw std::runtime_error("Unsupported object-valued boolean attribute");
}
void write_attribute(World& world, Row object, std::string_view name, Row value) {
    auto& source = world.source;
    Row fields = source.field(world.resolve(object), "fields");
    if (source.find(fields, name) != missing) {
        source.put(fields, name, value);
        return;
    }
    Row extras = source.find(fields, "_extra_attrs");
    if (extras != missing && source.is_null(extras)) {
        extras = world.new_dictionary();
        source.put(fields, "_extra_attrs", extras);
    }
    if (extras != missing && !source.is_null(extras)) {
        Row resolved_extras = world.resolve(extras);
        Row entries = source.field(resolved_extras, "items");
        const auto& list = source.nodes[entries];
        for (uint32_t i = 0; i < list.count; ++i) {
            Row entry = source.edges[list.start + i];
            Row k = source.edges[source.nodes[entry].start];
            if (source.nodes[k].tag == 's' && source.string(k) == name) {
                source.edges[source.nodes[entry].start + 1] = value;
                return;
            }
        }
        Row key = source.add_text(name);
        Row pair = source.add_collection('l', {key, value});
        source.append_child(entries, pair);
        Row keys = source.field(resolved_extras, "insertion_keys");
        source.append_child(keys, key);
        return;
    }
    source.put(fields, name, value);
}
}

Row World::dictionary_find(Row object, std::string_view key) const {
    Row entries = source.field(resolve(object), "items");
    const auto& list = source.nodes[entries];
    const Row* list_edges = source.edges.data() + list.start;
    const Node* all_nodes = source.nodes.data();
    const char* txt = source.text.data();
    const size_t key_len = key.size();
    for (uint32_t i = 0; i < list.count; ++i) {
        const auto& pair_node = all_nodes[list_edges[i]];
        const Row k_row = source.edges[pair_node.start];
        const auto& k = all_nodes[k_row];
        if (k.tag == 's' && k.count == key_len && std::memcmp(txt + k.start, key.data(), key_len) == 0)
            return source.edges[pair_node.start + 1];
    }
    return missing;
}
void World::dictionary_put(Row object, std::string_view key, Row value) {
    object = resolve(object);
    Row entries = source.field(object, "items");
    const auto& list = source.nodes[entries];
    for (uint32_t i = 0; i < list.count; ++i) {
        Row entry = source.edges[list.start + i];
        Row k = source.edges[source.nodes[entry].start];
        if (source.nodes[k].tag == 's' && source.string(k) == key) {
            source.edges[source.nodes[entry].start + 1] = value;
            sync_farm_field(object, key, value);
            sync_crop_field(object, key, value);
            return;
        }
    }
    Row name = source.add_text(key);
    Row pair = source.add_collection('l', {name, value});
    source.append_child(entries, pair);
    Row keys = source.field(object, "insertion_keys");
    source.append_child(keys, name);
    sync_farm_field(object, key, value);
    sync_crop_field(object, key, value);
}
Row World::register_object(Row object) {
    Row identity = source.add_number(0);
    source.set_integer(identity, objects.size());
    source.put(object, "id", identity);
    objects.push_back(object);
    Row table = source.field(source.field(source.field(source.root, "state"), "graph"), "objects");
    source.append_child(table, object);
    Row reference = source.add_collection('o', {});
    source.put(reference, "ref", identity);
    return reference;
}
void World::dictionary_erase(Row object, std::string_view key) {
    object = resolve(object);
    Row entries = source.field(object, "items");
    Row keys = source.field(object, "insertion_keys");
    std::vector<Row> rows, ordered;
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row entry = source.child(entries, i);
        Row name = source.child(entry, 0);
        if (source.nodes[name].tag != 's' || source.string(name) != key) rows.push_back(entry);
    }
    for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
        Row name = source.child(keys, i);
        if (source.nodes[name].tag != 's' || source.string(name) != key) ordered.push_back(name);
    }
    source.replace_children(entries, rows);
    source.replace_children(keys, ordered);
}
Row World::new_list(const std::vector<Row>& values) {
    Row object = source.add_collection('o', {});
    source.put(object, "type", source.add_text("builtins.list"));
    source.put(object, "items", source.add_collection('l', values));
    return register_object(object);
}
Row World::new_set(const std::vector<Row>& values) {
    Row object = source.add_collection('o', {});
    source.put(object, "type", source.add_text("builtins.set"));
    source.put(object, "items", source.add_collection('l', values));
    return register_object(object);
}
Row World::new_instance(std::string_view type, Row fields) {
    Row object = source.add_collection('o', {});
    source.put(object, "type", source.add_text(type));
    source.put(object, "fields", fields);
    return register_object(object);
}
Row World::clone_mutable(Row value, size_t depth) {
    if (depth > 64) throw std::runtime_error("Object graph too deep to clone");
    switch (source.nodes.at(value).tag) {
    case 'i': {
        const Node node = source.nodes.at(value);
        if (node.has_int) return source.add_integer(node.int_value);
        Row copy = source.nodes.size();
        source.nodes.push_back(node);
        return copy;
    }
    case 'd': return source.add_number(source.numeric(value));
    case 't': return source.add_boolean(true);
    case 'f': return source.add_boolean(false);
    case 'n': return source.add_null();
    case 's': return source.add_text(source.string(value));
    case 'o': break;
    default: return value;
    }
    Row object = resolve(value);
    Row type = source.find(object, "type");
    if (type == missing) return value;
    auto name = source.string(type);
    if (name == "food_inventory.FoodInventory") {
        Row items = source.field(object, "items");
        std::vector<Row> copy;
        copy.reserve(source.nodes[items].count);
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            copy.push_back(clone_mutable(source.child(items, i), depth + 1));
        Row clone = source.add_collection('o', {});
        source.put(clone, "type", source.add_text(name));
        source.put(clone, "items", source.add_collection('l', copy));
        return register_object(clone);
    }
    if (name == "builtins.list") {
        Row items = source.field(object, "items");
        std::vector<Row> copy;
        copy.reserve(source.nodes[items].count);
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            copy.push_back(clone_mutable(source.child(items, i), depth + 1));
        return new_list(copy);
    }
    if (name == "builtins.set") {
        Row items = source.field(object, "items");
        std::vector<Row> copy;
        copy.reserve(source.nodes[items].count);
        for (uint32_t i = 0; i < source.nodes[items].count; ++i)
            copy.push_back(clone_mutable(source.child(items, i), depth + 1));
        return new_set(copy);
    }
    if (name == "builtins.dict" || name == "collections.defaultdict") {
        Row items = source.field(object, "items");
        std::vector<std::pair<Row, Row>> copy;
        copy.reserve(source.nodes[items].count);
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
            Row entry = source.child(items, i);
            copy.emplace_back(clone_mutable(source.child(entry, 0), depth + 1),
                              clone_mutable(source.child(entry, 1), depth + 1));
        }
        return new_dictionary(copy);
    }
    return value;
}
Row World::clone_instance(Row object) {
    object = resolve(object);
    Row original_fields = source.field(object, "fields");
    Row fields = source.add_collection('o', {});
    for (uint32_t i = 0; i < source.nodes[original_fields].count; i += 2) {
        Row key = source.child(original_fields, i);
        Row value = source.child(original_fields, i + 1);
        source.put(fields, source.string(key), clone_mutable(value));
    }
    return new_instance(source.string(source.field(object, "type")), fields);
}
Row World::new_dictionary() {
    Row reference = new_list({});
    Row object = resolve(reference);
    source.put(object, "type", source.add_text("builtins.dict"));
    source.put(object, "insertion_keys", source.add_collection('l', {}));
    return reference;
}
Row World::reference(Row object) {
    object = resolve(object);
    Row value = source.add_collection('o', {});
    source.put(value, "ref", source.field(object, "id"));
    return value;
}
Row World::new_dictionary(const std::vector<std::pair<Row, Row>>& entries) {
    Row dictionary = new_dictionary();
    std::vector<Row> items, keys;
    items.reserve(entries.size()); keys.reserve(entries.size());
    for (const auto& entry : entries) {
        items.push_back(source.add_collection('l', {entry.first, entry.second}));
        keys.push_back(entry.first);
    }
    source.replace_children(source.field(resolve(dictionary), "items"), items);
    source.replace_children(source.field(resolve(dictionary), "insertion_keys"), keys);
    return dictionary;
}
Row World::object_of_type(std::string_view type) const {
    constexpr std::string_view random_cache_type = "random_cache.RandomCache";
    if (type == random_cache_type && random_cache_lookup_done) {
        if (random_cache_object == missing) throw std::runtime_error("Missing singleton type");
        return random_cache_object;
    }
    Row match = missing;
    for (Row object : objects) {
        if (source.string(source.field(object, "type")) == type) {
            if (match != missing) throw std::runtime_error("Ambiguous singleton type");
            match = object;
        }
    }
    if (type == random_cache_type) {
        random_cache_lookup_done = true;
        random_cache_object = match;
    }
    if (match == missing) throw std::runtime_error("Missing singleton type");
    return match;
}
Row World::government_for_actor(Row actor) const {
    actor = resolve(actor);
    const Row actor_id = source.find(source.find(actor, "fields"), "id");
    if (actor_id == missing || source.is_null(actor_id)) return missing;
    auto government = government_by_citizen.find(source.integer(actor_id));
    return government == government_by_citizen.end() ? missing : government->second;
}
void World::register_citizen(Row government, uint64_t actor_id) {
    government_by_citizen.try_emplace(actor_id, resolve(government));
}
Row World::actor_object(uint64_t id) const {
    auto found = actor_objects_by_id.find(id);
    return found == actor_objects_by_id.end() ? missing : found->second;
}
Row World::actor_row(Row object) const {
    if (object == missing) return missing;
    object = resolve(object);
    return object < actor_rows_by_object.size() ? actor_rows_by_object[object] : missing;
}
Row World::farm_row(Row object) const {
    if (object == missing) return missing;
    object = resolve(object);
    return object < farms.rows_by_object.size() ? farms.rows_by_object[object] : missing;
}
Row World::crop_farm_row(Row object) const {
    if (object == missing) return missing;
    object = resolve(object);
    return object < farms.rows_by_crop_object.size() ? farms.rows_by_crop_object[object] : missing;
}
void World::sync_crop_field(Row crop, std::string_view key, Row value) {
    const Row row = crop_farm_row(crop);
    if (row == missing) return;
    auto present = [&](Row cell) { return cell != missing && !source.is_null(cell); };
    if (key == "epoch") {
        farms.crop_epoch_present[row] = present(value);
        farms.crop_epochs[row] = present(value) ? source.integer(value) : 0;
    } else if (key == "planted_area") {
        farms.crop_planted_area[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "seed_used") {
        farms.crop_seed_used[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "sow_work") {
        farms.crop_sow_work[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "tend_work") {
        farms.crop_tend_work[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "harvest_work") {
        farms.crop_harvest_work[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "growth_sum") {
        farms.crop_growth_sum[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "harvested") {
        farms.crop_harvested[row] = present(value) ? source.numeric(value) : 0;
    } else if (key == "growth_count") {
        farms.crop_growth_counts[row] = present(value) ? source.integer(value) : 0;
    } else if (key == "potential") {
        farms.crop_potential_present[row] = present(value);
        farms.crop_potential[row] = present(value) ? source.numeric(value) : -1;
    } else if (key == "last_turn") {
        farms.crop_last_turn_present[row] = present(value);
        farms.crop_last_turns[row] = present(value) ? source.integer(value) : UINT64_MAX;
    } else if (key == "closed") {
        farms.crop_closed[row] = value != missing && source.nodes[value].tag == 't';
    }
}
void World::start_crop(Row farm, uint64_t epoch, double planted_area, double seed_used) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Invalid farm row for crop initialization");
    const Row prior = farms.crops[row];
    if (prior != missing && prior < farms.rows_by_crop_object.size()
            && farms.rows_by_crop_object[prior] == row)
        farms.rows_by_crop_object[prior] = missing;
    farms.crops[row] = missing;
    farms.crop_present[row] = 1;
    farms.crop_new[row] = 1;
    farms.crop_dirty_order[row].clear();
    farms.crop_epochs[row] = epoch;
    farms.crop_epoch_present[row] = 1;
    farms.crop_last_turns[row] = UINT64_MAX;
    farms.crop_last_turn_present[row] = 0;
    farms.crop_growth_counts[row] = 0;
    farms.crop_planted_area[row] = planted_area;
    farms.crop_seed_used[row] = seed_used;
    farms.crop_sow_work[row] = 0;
    farms.crop_tend_work[row] = 0;
    farms.crop_harvest_work[row] = 0;
    farms.crop_growth_sum[row] = 0;
    farms.crop_harvested[row] = 0;
    farms.crop_potential[row] = -1;
    farms.crop_potential_present[row] = 0;
    farms.crop_closed[row] = 0;
}
void World::set_crop_number(Row row, std::string_view key, double value) {
    if (row >= farms.objects.size()) throw std::out_of_range("Invalid farm row for crop value");
    static constexpr std::array<std::string_view, 12> keys = {
        "epoch", "planted_area", "seed_used", "sow_work", "tend_work", "harvest_work",
        "growth_sum", "harvested", "growth_count", "potential", "last_turn", "closed"};
    auto it = std::find(keys.begin(), keys.end(), key);
    if (it == keys.end()) throw std::invalid_argument("Unknown crop field");
    farms.crop_present[row] = 1;
    const uint8_t field = uint8_t(it - keys.begin());
    if (!farms.crop_new[row]
            && std::find(farms.crop_dirty_order[row].begin(), farms.crop_dirty_order[row].end(), field)
                == farms.crop_dirty_order[row].end())
        farms.crop_dirty_order[row].push_back(field);
    if (key == "planted_area") farms.crop_planted_area[row] = value;
    else if (key == "seed_used") farms.crop_seed_used[row] = value;
    else if (key == "sow_work") farms.crop_sow_work[row] = value;
    else if (key == "tend_work") farms.crop_tend_work[row] = value;
    else if (key == "harvest_work") farms.crop_harvest_work[row] = value;
    else if (key == "growth_sum") farms.crop_growth_sum[row] = value;
    else if (key == "harvested") farms.crop_harvested[row] = value;
    else if (key == "potential") {
        farms.crop_potential[row] = value;
        farms.crop_potential_present[row] = 1;
    } else throw std::invalid_argument("Crop field is not numeric");
}
void World::set_crop_integer(Row row, std::string_view key, uint64_t value) {
    if (row >= farms.objects.size()) throw std::out_of_range("Invalid farm row for crop integer");
    static constexpr std::array<std::string_view, 12> keys = {
        "epoch", "planted_area", "seed_used", "sow_work", "tend_work", "harvest_work",
        "growth_sum", "harvested", "growth_count", "potential", "last_turn", "closed"};
    auto it = std::find(keys.begin(), keys.end(), key);
    if (it == keys.end()) throw std::invalid_argument("Unknown crop field");
    farms.crop_present[row] = 1;
    const uint8_t field = uint8_t(it - keys.begin());
    if (!farms.crop_new[row]
            && std::find(farms.crop_dirty_order[row].begin(), farms.crop_dirty_order[row].end(), field)
                == farms.crop_dirty_order[row].end())
        farms.crop_dirty_order[row].push_back(field);
    if (key == "epoch") {
        farms.crop_epochs[row] = value;
        farms.crop_epoch_present[row] = 1;
    } else if (key == "growth_count") farms.crop_growth_counts[row] = value;
    else if (key == "last_turn") {
        farms.crop_last_turns[row] = value;
        farms.crop_last_turn_present[row] = 1;
    } else throw std::invalid_argument("Crop field is not integer");
}
void World::set_crop_closed(Row row, bool value) {
    if (row >= farms.objects.size()) throw std::out_of_range("Invalid farm row for crop closed flag");
    farms.crop_present[row] = 1;
    if (!farms.crop_new[row] && std::find(farms.crop_dirty_order[row].begin(), farms.crop_dirty_order[row].end(), 11)
            == farms.crop_dirty_order[row].end())
        farms.crop_dirty_order[row].push_back(11);
    farms.crop_closed[row] = value;
}
void World::flush_crop_records() {
    static constexpr std::array<std::string_view, 12> keys = {
        "epoch", "planted_area", "seed_used", "sow_work", "tend_work", "harvest_work",
        "growth_sum", "harvested", "growth_count", "potential", "last_turn", "closed"};
    auto write = [&](Row row, Row crop, uint8_t field) {
        const auto key = keys[field];
        Row value = missing;
        switch (field) {
        case 0: value = farms.crop_epoch_present[row] ? source.add_integer(farms.crop_epochs[row]) : source.add_null(); break;
        case 1: value = source.add_number(farms.crop_planted_area[row]); break;
        case 2: value = source.add_number(farms.crop_seed_used[row]); break;
        case 3: value = source.add_number(farms.crop_sow_work[row]); break;
        case 4: value = source.add_number(farms.crop_tend_work[row]); break;
        case 5: value = source.add_number(farms.crop_harvest_work[row]); break;
        case 6: value = source.add_number(farms.crop_growth_sum[row]); break;
        case 7: value = source.add_number(farms.crop_harvested[row]); break;
        case 8: value = source.add_integer(farms.crop_growth_counts[row]); break;
        case 9: value = farms.crop_potential_present[row] ? source.add_number(farms.crop_potential[row]) : source.add_null(); break;
        case 10: value = farms.crop_last_turn_present[row] ? source.add_integer(farms.crop_last_turns[row]) : source.add_null(); break;
        case 11: value = source.add_boolean(farms.crop_closed[row]); break;
        }
        dictionary_put(crop, key, value);
    };
    for (Row row = 0; row < farms.objects.size(); ++row) {
        if (!farms.crop_present[row] || (!farms.crop_new[row] && farms.crop_dirty_order[row].empty())) continue;
        Row crop = farms.crops[row];
        if (farms.crop_new[row] || crop == missing) {
            crop = new_dictionary();
            dictionary_put(farms.objects[row], "crop", crop);
            farms.crops[row] = crop;
        }
        if (farms.crop_new[row]) {
            for (uint8_t field = 0; field < keys.size(); ++field) write(row, crop, field);
        } else {
            for (uint8_t field : farms.crop_dirty_order[row]) write(row, crop, field);
        }
        farms.crop_new[row] = 0;
        farms.crop_dirty_order[row].clear();
    }
}
void World::sync_farm_field(Row farm, std::string_view key, Row value) {
    const Row row = farm_row(farm);
    if (row == missing) return;
    if (key == "id") {
        farms.ids[row] = source.is_null(value) ? std::string{} : std::string(source.string(value));
    } else if (key == "plot_id") {
        farms.plot_ids[row] = source.is_null(value) ? std::string{} : std::string(source.string(value));
    } else if (key == "operator_id") {
        farms.operator_ids[row] = value == missing || source.is_null(value) ? UINT64_MAX : source.integer(value);
        farms.operators[row] = farms.operator_ids[row] == UINT64_MAX ? missing
            : actor_row(actor_object(farms.operator_ids[row]));
    } else if (key == "employer_id") {
        farms.employer_present[row] = value != missing;
        farms.employer_is_null[row] = value == missing || source.is_null(value);
        farms.employer_ids[row] = value == missing || source.is_null(value) ? UINT64_MAX : source.integer(value);
        farms.employers[row] = value == missing || source.is_null(value) ? missing
            : actor_row(actor_object(source.integer(value)));
    } else if (key == "area") {
        farms.area[row] = value == missing || source.is_null(value) ? 0 : source.numeric(value);
    } else if (key == "food_milli") {
        farms.food_milli[row] = value == missing || source.is_null(value) ? 0 : source.numeric(value);
    } else if (key == "storage_capacity") {
        farms.storage_capacity[row] = value == missing || source.is_null(value) ? 0 : source.numeric(value);
    } else if (key == "loss_remainder") {
        farms.loss_remainder[row] = value == missing || source.is_null(value) ? 0 : source.numeric(value);
    } else if (key == "harvest_total") {
        farms.harvest_total[row] = value == missing || source.is_null(value) ? 0 : source.numeric(value);
    } else if (key == "created_turn") {
        farms.created_turns[row] = value == missing || source.is_null(value) ? 0 : source.integer(value);
    } else if (key == "crop") {
        const Row prior = farms.crops[row];
        if (prior != missing && prior < farms.rows_by_crop_object.size()
                && farms.rows_by_crop_object[prior] == row)
            farms.rows_by_crop_object[prior] = missing;
        farms.crops[row] = value == missing || source.is_null(value) ? missing : resolve(value);
        farms.crop_present[row] = value != missing && !source.is_null(value);
        if (farms.crop_present[row]) {
            farms.rows_by_crop_object.resize(source.nodes.size(), missing);
            const Row crop = farms.crops[row];
            farms.rows_by_crop_object[crop] = row;
            if (!farms.crop_new[row])
                for (auto name : {"epoch", "planted_area", "seed_used", "sow_work", "tend_work", "harvest_work",
                                  "growth_sum", "harvested", "growth_count", "potential", "last_turn", "closed"})
                    sync_crop_field(crop, name, dictionary_find(crop, name));
        }
    } else if (key == "work_history") {
        farms.work_histories[row] = value == missing || source.is_null(value) ? missing : resolve(value);
        if (!farms.work_history_dirty[row]) {
            auto& history = farms.work_history_values[row];
            history.clear();
            const Row object = farms.work_histories[row];
            if (object != missing) {
                const Row keys = source.field(object, "insertion_keys");
                for (uint32_t i = 0; i < source.nodes[keys].count; ++i) {
                    const Row key_row = source.child(keys, i);
                    const Row item = dictionary_find(object, source.string(key_row));
                    if (item != missing && !source.is_null(item))
                        history.emplace_back(std::string(source.string(key_row)), source.numeric(item));
                }
            }
        }
    }
}
void World::set_farm_operator(Row farm, uint64_t actor_id) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Unknown farm operator target");
    farms.operator_ids[row] = actor_id;
    farms.operators[row] = actor_row(actor_object(actor_id));
    farms.operator_dirty[row] = 1;
}
void World::set_farm_employer(Row farm, bool is_null, uint64_t actor_id) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Unknown farm employer target");
    farms.employer_present[row] = 1;
    farms.employer_is_null[row] = is_null;
    farms.employer_ids[row] = is_null ? UINT64_MAX : actor_id;
    farms.employers[row] = is_null ? missing : actor_row(actor_object(actor_id));
    farms.employer_dirty[row] = 1;
}
void World::set_farm_number(Row farm, std::string_view key, double value) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Unknown farm numeric target");
    if (key == "area") {
        farms.area[row] = value;
        farms.area_dirty[row] = 1;
    } else if (key == "storage_capacity") {
        farms.storage_capacity[row] = value;
        farms.storage_dirty[row] = 1;
    } else if (key == "harvest_total") {
        farms.harvest_total[row] = value;
        farms.harvest_total_dirty[row] = 1;
    } else if (key == "loss_remainder") {
        farms.loss_remainder[row] = value;
        farms.loss_remainder_dirty[row] = 1;
    } else throw std::invalid_argument("Unknown mutable farm numeric field");
}
void World::set_farm_food(Row farm, double value) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Unknown farm food target");
    farms.food_milli[row] = value;
    farms.food_dirty[row] = 1;
}
void World::record_farm_work(Row farm, uint64_t turn, double supplied) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Unknown farm work-history target");
    auto& history = farms.work_history_values[row];
    const std::string key = std::to_string(turn);
    auto found = std::find_if(history.begin(), history.end(), [&](const auto& entry) { return entry.first == key; });
    if (found == history.end()) history.emplace_back(key, supplied);
    else found->second = supplied;
    while (history.size() > 30) history.erase(history.begin());
    farms.work_history_dirty[row] = 1;
}
void World::set_farm_planting_plan(Row farm, uint64_t turn, double area, double need, double stock) {
    const Row row = farm;
    if (row >= farms.objects.size()) throw std::out_of_range("Unknown farm planting-plan target");
    farms.planting_plan_turns[row] = turn;
    farms.planting_plan_area[row] = area;
    farms.planting_plan_need[row] = need;
    farms.planting_plan_stock[row] = stock;
    farms.planting_plan_dirty[row] = 1;
}
void World::flush_seasonal_work_orders(Row region) {
    if (region >= regions.objects.size()) throw std::out_of_range("Unknown seasonal work-order region");
    Row list = regions.seasonal_work_orders[region];
    if (list == missing || source.is_null(list)) {
        list = new_list({});
        set_attribute(regions.objects[region], "seasonal_work_orders", list);
    }
    const Row entries = source.field(resolve(list), "items");
    for (auto& order : regions.seasonal_work_order_records[region]) {
        if (order.object != missing) continue;
        Row record = new_dictionary();
        dictionary_put(record, "turn", source.add_integer(static_cast<int64_t>(order.turn)));
        dictionary_put(record, "program_id", source.add_null());
        dictionary_put(record, "farm_id", source.add_text(order.farm_id));
        dictionary_put(record, "payer_id", source.add_integer(static_cast<int64_t>(order.payer_id)));
        dictionary_put(record, "pay_rate", source.add_number(order.pay_rate));
        dictionary_put(record, "quantity", source.add_number(order.quantity));
        dictionary_put(record, "delivered", source.add_number(order.delivered));
        dictionary_put(record, "completed", source.add_boolean(order.completed));
        order.object = record;
        source.append_child(entries, record);
    }
}
void World::flush_farm_records() {
    for (Row region = 0; region < regions.objects.size(); ++region) {
        bool pending = false;
        for (Row row = 0; row < farms.objects.size(); ++row)
            pending = pending || (farms.regions[row] == region && farms.new_records[row]
                                  && farms.objects[row] == missing);
        Row book = attribute(regions.objects[region], "farms");
        if (pending && (book == missing || source.is_null(book)))
            set_attribute(regions.objects[region], "farms", new_dictionary());
    }
    for (Row row = 0; row < farms.objects.size(); ++row) {
        if (farms.new_records[row] && farms.objects[row] == missing) {
            const Row region = farms.regions[row];
            Row farm = new_dictionary();
            dictionary_put(farm, "id", source.add_text(farms.ids[row]));
            dictionary_put(farm, "plot_id", source.add_text(farms.plot_ids[row]));
            dictionary_put(farm, "operator_id", source.add_integer(int64_t(farms.operator_ids[row])));
            dictionary_put(farm, "area", source.add_number(farms.area[row]));
            dictionary_put(farm, "food_milli", source.add_integer(int64_t(farms.food_milli[row])));
            dictionary_put(farm, "crop", source.add_null());
            dictionary_put(farm, "created_turn", source.add_integer(int64_t(farms.created_turns[row])));
            dictionary_put(farm, "loss_remainder", source.add_number(farms.loss_remainder[row]));
            dictionary_put(farm, "storage_capacity", source.add_number(farms.storage_capacity[row]));
            Row history = new_dictionary();
            dictionary_put(farm, "work_history", history);
            farms.work_histories[row] = history;
            dictionary_put(farm, "harvest_total", source.add_number(farms.harvest_total[row]));
            dictionary_put(farm, "employer_id", source.add_null());
            farms.objects[row] = farm;
            farms.rows_by_object.resize(source.nodes.size(), missing);
            farms.rows_by_object[resolve(farm)] = row;
            Row book = attribute(regions.objects[region], "farms");
            dictionary_put(book, farms.key_names[row], farm);
            register_farm(region, source.add_text(farms.key_names[row]), farm);
            farms.new_records[row] = 0;
        }
        Row farm = farms.objects[row];
        if (farms.operator_dirty[row])
            dictionary_put(farm, "operator_id", source.add_integer(int64_t(farms.operator_ids[row])));
        if (farms.employer_dirty[row])
            dictionary_put(farm, "employer_id", farms.employer_is_null[row] ? source.add_null()
                : source.add_integer(int64_t(farms.employer_ids[row])));
        if (farms.area_dirty[row]) dictionary_put(farm, "area", source.add_number(farms.area[row]));
        if (farms.food_dirty[row]) dictionary_put(farm, "food_milli", source.add_integer(int64_t(farms.food_milli[row])));
        if (farms.storage_dirty[row]) dictionary_put(farm, "storage_capacity", source.add_number(farms.storage_capacity[row]));
        if (farms.harvest_total_dirty[row]) dictionary_put(farm, "harvest_total", source.add_number(farms.harvest_total[row]));
        if (farms.loss_remainder_dirty[row]) dictionary_put(farm, "loss_remainder", source.add_number(farms.loss_remainder[row]));
        if (farms.planting_plan_dirty[row]) {
            Row plan = new_dictionary();
            dictionary_put(plan, "turn", source.add_integer(farms.planting_plan_turns[row]));
            dictionary_put(plan, "area", source.add_number(farms.planting_plan_area[row]));
            dictionary_put(plan, "expected_need_share", source.add_number(farms.planting_plan_need[row]));
            dictionary_put(plan, "expected_stock_at_harvest", source.add_number(farms.planting_plan_stock[row]));
            dictionary_put(farm, "planting_plan", plan);
        }
        if (farms.work_history_dirty[row]) {
            Row history = farms.work_histories[row];
            if (history == missing || source.is_null(history)) {
                history = new_dictionary();
                dictionary_put(farm, "work_history", history);
            }
            Row keys = source.field(resolve(history), "insertion_keys");
            while (source.nodes[keys].count) {
                const Row key = source.child(keys, 0);
                dictionary_erase(history, source.string(key));
            }
            for (const auto& [key, hours] : farms.work_history_values[row])
                dictionary_put(history, key, source.add_number(hours));
            farms.work_history_dirty[row] = 0;
        }
        farms.operator_dirty[row] = farms.employer_dirty[row] = 0;
        farms.area_dirty[row] = farms.food_dirty[row] = farms.storage_dirty[row] = farms.harvest_total_dirty[row]
            = farms.loss_remainder_dirty[row] = 0;
        farms.planting_plan_dirty[row] = 0;
    }
}
Row World::append_farm_record(Row region, Row key, std::string key_name, Row object, bool is_new) {
    if (region >= regions.objects.size()) throw std::out_of_range("Invalid region for farm record");
    const Row row = farms.objects.size();
    farms.objects.push_back(object);
    farms.keys.push_back(key);
    farms.regions.push_back(region);
    farms.operators.push_back(missing);
    farms.employers.push_back(missing);
    farms.crops.push_back(missing);
    farms.work_histories.push_back(missing);
    farms.ids.emplace_back();
    farms.key_names.push_back(std::move(key_name));
    farms.plot_ids.emplace_back();
    farms.operator_ids.push_back(UINT64_MAX);
    farms.employer_ids.push_back(UINT64_MAX);
    farms.created_turns.push_back(0);
    farms.area.push_back(0);
    farms.food_milli.push_back(0);
    farms.storage_capacity.push_back(0);
    farms.loss_remainder.push_back(0);
    farms.harvest_total.push_back(0);
    farms.employer_present.push_back(0);
    farms.employer_is_null.push_back(1);
    farms.operator_dirty.push_back(0);
    farms.employer_dirty.push_back(0);
    farms.area_dirty.push_back(0);
    farms.food_dirty.push_back(0);
    farms.storage_dirty.push_back(0);
    farms.harvest_total_dirty.push_back(0);
    farms.loss_remainder_dirty.push_back(0);
    farms.crop_epochs.push_back(0);
    farms.crop_last_turns.push_back(UINT64_MAX);
    farms.crop_growth_counts.push_back(0);
    farms.crop_planted_area.push_back(0);
    farms.crop_seed_used.push_back(0);
    farms.crop_sow_work.push_back(0);
    farms.crop_tend_work.push_back(0);
    farms.crop_harvest_work.push_back(0);
    farms.crop_growth_sum.push_back(0);
    farms.crop_harvested.push_back(0);
    farms.crop_potential.push_back(-1);
    farms.crop_present.push_back(0);
    farms.crop_epoch_present.push_back(0);
    farms.crop_last_turn_present.push_back(0);
    farms.crop_potential_present.push_back(0);
    farms.crop_closed.push_back(0);
    farms.crop_new.push_back(0);
    farms.new_records.push_back(is_new);
    farms.crop_dirty_order.emplace_back();
    farms.work_history_values.emplace_back();
    farms.work_history_dirty.push_back(0);
    farms.planting_plan_dirty.push_back(0);
    farms.planting_plan_turns.push_back(0);
    farms.planting_plan_area.push_back(0);
    farms.planting_plan_need.push_back(0);
    farms.planting_plan_stock.push_back(0);
    auto& rows = farms.region_rows.at(region);
    if (std::find(rows.begin(), rows.end(), row) == rows.end()) rows.push_back(row);
    return row;
}
void World::register_farm(Row region, Row key, Row object) {
    if (region >= regions.objects.size()) throw std::out_of_range("Invalid region for farm record");
    object = resolve(object);
    farms.rows_by_object.resize(source.nodes.size(), missing);
    Row row = object < farms.rows_by_object.size() ? farms.rows_by_object[object] : missing;
    const std::string key_name(source.string(key));
    if (row == missing) {
        row = append_farm_record(region, key, key_name, object, false);
        farms.rows_by_object[object] = row;
        for (auto name : {"id", "plot_id", "operator_id", "employer_id", "area", "food_milli",
                          "storage_capacity", "loss_remainder", "harvest_total", "created_turn", "crop", "work_history"})
            sync_farm_field(object, name, dictionary_find(object, name));
    } else {
        farms.keys[row] = key;
        farms.key_names[row] = key_name;
        farms.regions[row] = region;
        auto& rows = farms.region_rows.at(region);
        if (std::find(rows.begin(), rows.end(), row) == rows.end()) rows.push_back(row);
    }
}
Row World::create_farm_record(Row region, std::string id, std::string plot, uint64_t operator_id,
                              double area, uint64_t created_turn, double storage_capacity) {
    const std::string key_name = id;
    const Row row = append_farm_record(region, missing, key_name, missing, true);
    farms.ids[row] = std::move(id);
    farms.plot_ids[row] = std::move(plot);
    farms.operator_ids[row] = operator_id;
    farms.operators[row] = actor_row(actor_object(operator_id));
    farms.area[row] = area;
    farms.created_turns[row] = created_turn;
    farms.storage_capacity[row] = storage_capacity;
    return row;
}
void World::index_region_farms(Row region) {
    if (region >= regions.objects.size()) throw std::out_of_range("Invalid region farm-book row");
    if (farms.region_rows.size() < regions.objects.size()) farms.region_rows.resize(regions.objects.size());
    auto& rows = farms.region_rows[region];
    rows.clear();
    Row book = attribute(regions.objects[region], "farms");
    if (book == missing || source.is_null(book)) return;
    book = resolve(book);
    Row items = source.field(book, "items");
    for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
        Row pair = source.child(items, i);
        register_farm(region, source.child(pair, 0), source.child(pair, 1));
    }
}
Row World::employer_slot(Row object) const {
    const Row actor = actor_row(object);
    if (actor != missing) return actors.employers.at(actor);
    const Row employer = attribute(object, "employer");
    return employer == missing || source.is_null(employer) ? missing : actor_row(resolve(employer));
}
bool World::has_actor_role(Row actor, ActorRole role) const {
    return (actors.role_flags.at(actor) & role) != 0;
}
Row World::region_row(Row object) const {
    object = resolve(object);
    return object < region_rows_by_object.size() ? region_rows_by_object[object] : missing;
}
Row World::region_recipe(Row region, Row good) const {
    if (region >= regions.objects.size() || good == missing || good >= regions.recipe_stride)
        return missing;
    return regions.recipe_rows[region * regions.recipe_stride + good];
}
Row World::region_recipe_key(Row region, Row good) const {
    if (region >= regions.objects.size() || good == missing || good >= regions.recipe_stride)
        return missing;
    return regions.recipe_key_rows[region * regions.recipe_stride + good];
}
std::string_view World::region_name_of(Row object) const {
    const Row region = region_row(object);
    if (region != missing) return region_name(region);
    const Row name = attribute(object, "name");
    return name == missing || source.is_null(name) ? std::string_view{} : source.string(name);
}
Row World::commodity_id(std::string_view name) const {
    auto found = commodity_ids.find(std::string(name));
    return found == commodity_ids.end() ? missing : found->second;
}
std::string_view World::commodity_name(Row id) const {
    return id < commodity_names.size() ? commodity_names[id] : std::string_view{};
}
double World::wallet_balance(Row actor, std::string_view currency) const {
    actor = resolve(actor);
    Row actor_row = this->actor_row(actor);
    auto currency_row = actors.wallet_currency_rows.find(std::string(currency));
    if (actor_row == missing || currency_row == actors.wallet_currency_rows.end()) return 0;
    return actors.wallet_balances[actors.wallet_cell(actor_row, currency_row->second)];
}
double World::wallet_balance_column(Row actor, Row currency_row) const {
    actor = resolve(actor);
    const Row actor_slot = this->actor_row(actor);
    if (actor_slot == missing || currency_row >= actors.wallet_currencies.size()) return 0;
    return actors.wallet_balances[actors.wallet_cell(actor_slot, currency_row)];
}
size_t World::wallet_order_size(Row actor) const {
    return actor < actors.wallet_order_counts.size() ? actors.wallet_order_counts[actor] : 0;
}
Row World::wallet_order_at(Row actor, size_t index) const {
    if (actor >= actors.wallet_order_counts.size() || index >= actors.wallet_order_counts[actor])
        throw std::out_of_range("Wallet order index outside actor row");
    return actors.wallet_order_columns[actors.wallet_cell(actor, index)];
}
void World::set_wallet_balance(Row actor, std::string_view currency, double amount) {
    actor = resolve(actor);
    const Row actor_slot = this->actor_row(actor);
    if (actor_slot == missing)
        throw std::runtime_error("Wallet owner is outside the native actor table");
    const Row currency_row = wallet_currency_row(currency);
    set_wallet_balance_column(actor, currency_row, amount);
}
void World::set_wallet_balance_column(Row actor, Row currency_row, double amount) {
    actor = resolve(actor);
    const Row actor_slot = this->actor_row(actor);
    if (actor_slot == missing)
        throw std::runtime_error("Wallet owner is outside the native actor table");
    if (currency_row >= actors.wallet_currencies.size())
        throw std::out_of_range("Wallet currency outside native currency table");
    const double value = amount > 0 ? amount : 0;
    actors.wallet_balances[actors.wallet_cell(actor_slot, currency_row)] = value;
    const size_t base = actors.wallet_cell(actor_slot, 0);
    size_t& order_count = actors.wallet_order_counts[actor_slot];
    if (std::find(actors.wallet_order_columns.begin() + base,
                  actors.wallet_order_columns.begin() + base + order_count, currency_row)
            == actors.wallet_order_columns.begin() + base + order_count)
        actors.wallet_order_columns[base + order_count++] = currency_row;
    size_t& dirty_count = actors.wallet_dirty_counts[actor_slot];
    if (std::find(actors.wallet_dirty_columns.begin() + base,
                  actors.wallet_dirty_columns.begin() + base + dirty_count, currency_row)
            == actors.wallet_dirty_columns.begin() + base + dirty_count)
        actors.wallet_dirty_columns[base + dirty_count++] = currency_row;
}
void World::flush_wallets_to_graph() {
    for (Row actor = 0; actor < actors.wallet_dirty_counts.size(); ++actor) {
        const size_t base = actors.wallet_cell(actor, 0);
        const size_t dirty_count = actors.wallet_dirty_counts[actor];
        if (!dirty_count) continue;
        Row wallets = attribute(actors.objects[actor], "wallets");
        if (wallets == missing || source.is_null(wallets)) {
            wallets = new_dictionary();
            set_attribute(actors.objects[actor], "wallets", wallets);
        }
        for (size_t i = 0; i < dirty_count; ++i) {
            const Row currency = actors.wallet_dirty_columns[base + i];
            dictionary_put(wallets, actors.wallet_currencies[currency],
                           source.add_number(actors.wallet_balances[actors.wallet_cell(actor, currency)]));
        }
        actors.wallet_dirty_counts[actor] = 0;
    }
}
void World::mark_actor_trade_inventory_dirty(Row actor, uint32_t good, bool exported, bool floating) {
    const Row cell = actors.inventory_offsets.at(actor) + good;
    if (cell >= actors.inventory_offsets.at(actor + 1))
        throw std::out_of_range("Actor trade inventory commodity outside schema");
    auto& dirty = exported ? actors.inventory_export_dirty : actors.inventory_foreign_dirty;
    auto& is_floating = exported ? actors.inventory_export_floating : actors.inventory_foreign_floating;
    dirty.at(cell) = 1;
    if (floating) is_floating.at(cell) = 1;
}
void World::flush_actor_trade_inventory_to_graph() {
    for (Row actor = 0; actor < actors.ids.size(); ++actor) {
        const Row object = actors.objects[actor];
        const Row stock = source.field(resolve(field(object, "inventory_export")), "items");
        const Row foreign = source.field(resolve(field(object, "inventory_foreign")), "items");
        const Row begin = actors.inventory_offsets[actor];
        const Row end = actors.inventory_offsets[actor + 1];
        for (Row cell = begin; cell < end; ++cell) {
            const Row good = cell - begin;
            const auto write = [&](Row list, double amount, bool floating) {
                Row value = source.child(list, good);
                if (floating || std::floor(amount) != amount) source.set_number(value, amount);
                else source.set_integer(value, static_cast<int64_t>(amount));
            };
            if (actors.inventory_export_dirty[cell])
                write(stock, actors.inventory_export[cell], actors.inventory_export_floating[cell]);
            if (actors.inventory_foreign_dirty[cell])
                write(foreign, actors.inventory_foreign[cell], actors.inventory_foreign_floating[cell]);
            actors.inventory_export_dirty[cell] = actors.inventory_foreign_dirty[cell] = 0;
        }
    }
}
double World::actor_inventory_graph_value(Row actor, uint32_t good) const {
    return actors.inventory_graph_values.at(actors.inventory_offsets.at(actor) + good);
}
bool World::actor_inventory_graph_is_floating(Row actor, uint32_t good) const {
    return actors.inventory_graph_floating.at(actors.inventory_offsets.at(actor) + good) != 0;
}
void World::set_actor_inventory_graph_number(Row actor, uint32_t good, double value) {
    const Row cell = actors.inventory_offsets.at(actor) + good;
    if (cell >= actors.inventory_offsets.at(actor + 1))
        throw std::out_of_range("Actor inventory commodity outside schema");
    actors.inventory_graph_values[cell] = value;
    actors.inventory_graph_floating[cell] = 1;
    actors.inventory_graph_dirty[cell] = 1;
}
void World::set_actor_inventory_graph_integer(Row actor, uint32_t good, int64_t value) {
    const Row cell = actors.inventory_offsets.at(actor) + good;
    if (cell >= actors.inventory_offsets.at(actor + 1))
        throw std::out_of_range("Actor inventory commodity outside schema");
    actors.inventory_graph_values[cell] = static_cast<double>(value);
    actors.inventory_graph_floating[cell] = 0;
    actors.inventory_graph_dirty[cell] = 1;
}
void World::flush_actor_inventory_to_graph() {
    for (Row actor = 0; actor < actors.ids.size(); ++actor) {
        const Row items = source.field(resolve(field(actors.objects[actor], "inventory")), "items");
        const Row begin = actors.inventory_offsets[actor];
        const Row end = actors.inventory_offsets[actor + 1];
        for (Row cell = begin; cell < end; ++cell) {
            if (!actors.inventory_graph_dirty[cell]) continue;
            const Row value = source.child(items, cell - begin);
            if (actors.inventory_graph_floating[cell]) source.set_number(value, actors.inventory_graph_values[cell]);
            else source.set_integer(value, static_cast<int64_t>(actors.inventory_graph_values[cell]));
            actors.inventory_graph_dirty[cell] = 0;
        }
    }
}
void World::set_actor_cost_basis_graph_number(Row actor, uint32_t good, double value) {
    const Row cell = actors.inventory_offsets.at(actor) + good;
    if (cell >= actors.inventory_offsets.at(actor + 1))
        throw std::out_of_range("Actor cost basis commodity outside schema");
    actors.cost_basis_graph_values[cell] = value;
    actors.cost_basis_graph_dirty[cell] = 1;
}
void World::flush_actor_cost_basis_to_graph() {
    for (Row actor = 0; actor < actors.ids.size(); ++actor) {
        const Row items = source.field(resolve(field(actors.objects[actor], "cost_basis")), "items");
        const Row begin = actors.inventory_offsets[actor];
        const Row end = actors.inventory_offsets[actor + 1];
        for (Row cell = begin; cell < end; ++cell) {
            if (!actors.cost_basis_graph_dirty[cell]) continue;
            source.set_number(source.child(items, cell - begin), actors.cost_basis_graph_values[cell]);
            actors.cost_basis_graph_dirty[cell] = 0;
        }
    }
}
void World::change_transit_inventory(Row actor, uint32_t good, double amount) {
    Row actor_slot = actor_row(actor);
    if (actor_slot == missing || good >= actors.inventory_offsets[actor_slot + 1] -
            actors.inventory_offsets[actor_slot])
        throw std::runtime_error("Transit cargo is outside the native actor inventory");
    actors.inventory_transit[actors.inventory_offsets[actor_slot] + good] += amount;
}
double World::parked_inventory(Row actor, Row region, uint32_t good) const {
    if (actor >= actors.parked_cargo.size()) return 0;
    for (const auto& cargo : actors.parked_cargo[actor])
        if (cargo.region == region) return good < cargo.goods.size() ? cargo.goods[good] : 0;
    return 0;
}
bool World::has_parked_inventory(Row actor, Row region) const {
    if (actor >= actors.parked_cargo.size()) return false;
    for (const auto& cargo : actors.parked_cargo[actor]) {
        if (cargo.region != region) continue;
        for (double amount : cargo.goods) if (amount != 0) return true;
        return false;
    }
    return false;
}
void World::set_parked_inventory(Row actor, Row region, uint32_t good, double amount) {
    Row actor_slot = actor_row(actor), region_slot = region_row(region);
    if (actor_slot == missing || region_slot == missing)
        throw std::runtime_error("Parked cargo owner or region is outside the native tables");
    auto& rows = actors.parked_cargo[actor_slot];
    auto found = std::find_if(rows.begin(), rows.end(), [&](const auto& row) { return row.region == region_slot; });
    if (found == rows.end()) {
        if (amount <= 0) return;
        Actors::ParkedCargo cargo;
        cargo.region = region_slot;
        cargo.goods.resize(actors.inventory_offsets[actor_slot + 1] - actors.inventory_offsets[actor_slot]);
        rows.push_back(std::move(cargo));
        found = std::prev(rows.end());
    }
    if (good >= found->goods.size()) throw std::out_of_range("Parked cargo commodity outside actor inventory");
    const double value = amount > 0 ? amount : 0;
    found->goods[good] = value;
    Row parked = attribute(actor, "parked_foreign");
    if (parked == missing || source.is_null(parked)) {
        parked = new_dictionary();
        set_attribute(actor, "parked_foreign", parked);
    }
    Row region_name = attribute(region, "name");
    std::string_view name = source.string(region_name);
    Row bucket = dictionary_find(parked, name);
    if (bucket == missing) {
        const Row length = actors.inventory_offsets[actor_slot + 1] - actors.inventory_offsets[actor_slot];
        std::vector<Row> zeros;
        zeros.reserve(length);
        for (Row i = 0; i < length; ++i) zeros.push_back(source.add_integer(0));
        bucket = new_list(zeros);
        dictionary_put(parked, name, bucket);
    }
    Row values = source.nodes[resolve(bucket)].tag == 'l' ? resolve(bucket) : source.field(resolve(bucket), "items");
    Row cell = source.child(values, good);
    if (source.nodes[cell].tag == 'i') source.set_integer(cell, static_cast<int64_t>(value));
    else source.set_number(cell, value);
}
void World::erase_parked_region(Row actor, Row region) {
    Row actor_slot = actor_row(actor), region_slot = region_row(region);
    if (actor_slot == missing || region_slot == missing) return;
    auto& rows = actors.parked_cargo[actor_slot];
    rows.erase(std::remove_if(rows.begin(), rows.end(),
        [&](const auto& cargo) { return cargo.region == region_slot; }), rows.end());
    Row parked = attribute(actor, "parked_foreign");
    if (parked != missing && !source.is_null(parked))
        dictionary_erase(parked, source.string(attribute(region, "name")));
}
void World::clear_parked_inventory(Row actor) {
    Row actor_slot = actor_row(actor);
    if (actor_slot != missing) actors.parked_cargo[actor_slot].clear();
}
Row World::graph_root() const {
    return source.field(source.field(source.field(source.root, "state"), "graph"), "root");
}
Row World::attribute(Row object, std::string_view name) const {
    Row fields = source.field(resolve(object), "fields");
    Row value = source.find(fields, name);
    if (value != missing) return value;
    Row extras = source.find(fields, "_extra_attrs");
    if (extras == missing || source.is_null(extras)) return missing;
    Row entries = source.field(resolve(extras), "items");
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row entry = source.child(entries, i);
        if (source.string(source.child(entry, 0)) == name) return source.child(entry, 1);
    }
    return missing;
}
bool World::flag(Row object, std::string_view name) const {
    const Row actor = actor_row(object);
    if (actor != missing) {
        if (name == "alive") return actors.alive.at(actor) != 0;
        if (name == "military_unit_id") return actors.military.at(actor) != 0;
        if (name == "business_closed") return actors.business_closed.at(actor) != 0;
        if (name == "in_workhouse") return actors.in_workhouse.at(actor) != 0;
        if (name == "company_store_enabled") return actors.company_store_enabled.at(actor) != 0;
        const uint8_t role = role_for_name(name);
        if (role) return (actors.role_flags.at(actor) & role) != 0;
    }
    Row value = attribute(object, name);
    return value == missing ? false : boolean_value(source, value);
}
bool World::actor_work_withheld(Row actor) const {
    return actors.work_withheld.at(actor) != 0;
}
size_t World::employee_count(Row actor) const {
    if (actors.employee_index_dirty) const_cast<World*>(this)->rebuild_employee_index();
    if (actor >= actors.ids.size()) throw std::out_of_range("Employee owner outside actor table");
    return actors.employee_offsets[actor + 1] - actors.employee_offsets[actor];
}
Row World::employee_at(Row actor, size_t index) const {
    if (actors.employee_index_dirty) const_cast<World*>(this)->rebuild_employee_index();
    if (actor >= actors.ids.size() || index >= actors.employee_offsets[actor + 1] - actors.employee_offsets[actor])
        throw std::out_of_range("Employee index outside employer range");
    return actors.employee_rows[actors.employee_offsets[actor] + index];
}
void World::rebuild_employee_index() {
    const Row actor_count = actors.ids.size();
    if (actors.employee_order.size() < actor_count) actors.employee_order.resize(actor_count, UINT64_MAX);
    std::vector<uint8_t> seen(actors.ids.size());
    for (Row employer = 0; employer < actors.objects.size(); ++employer) {
        const Row list = attribute(actors.objects[employer], "employees");
        if (list == missing || source.is_null(list)) continue;
        const Row items = source.field(resolve(list), "items");
        for (uint32_t i = 0; i < source.nodes[items].count; ++i) {
            const Row worker = actor_row(resolve(source.child(items, i)));
            if (worker == missing || actors.employers[worker] != employer || seen[worker]) continue;
            if (actors.employee_order[worker] == UINT64_MAX)
                actors.employee_order[worker] = actors.next_employee_order++;
            seen[worker] = 1;
        }
    }
    for (Row actor = 0; actor < actors.employers.size(); ++actor) {
        const Row employer = actors.employers[actor];
        if (employer != missing && !seen[actor] && actors.employee_order[actor] == UINT64_MAX)
            actors.employee_order[actor] = actors.next_employee_order++;
    }
    std::vector<Row> employees;
    employees.reserve(actor_count);
    for (Row actor = 0; actor < actor_count; ++actor)
        if (actors.employers[actor] != missing) employees.push_back(actor);
    std::sort(employees.begin(), employees.end(), [&](Row left, Row right) {
        const Row left_employer = actors.employers[left], right_employer = actors.employers[right];
        return left_employer != right_employer ? left_employer < right_employer
            : actors.employee_order[left] < actors.employee_order[right];
    });
    actors.employee_offsets.assign(actor_count + 1, 0);
    for (Row employee : employees) ++actors.employee_offsets[actors.employers[employee] + 1];
    for (Row employer = 1; employer < actors.employee_offsets.size(); ++employer)
        actors.employee_offsets[employer] += actors.employee_offsets[employer - 1];
    actors.employee_rows.swap(employees);
    actors.employee_index_dirty = false;
}
void World::set_attribute(Row object, std::string_view name, Row value) {
    const Row actor = actor_row(object);
    if (actor != missing && name == "cash") {
        const double amount = source.numeric(value);
        const bool floating = actors.cash_floating[actor] || source.nodes[value].tag == 'd'
            || amount != actors.cash[actor];
        set_actor_cash(actor, amount, floating);
        return;
    }
    const Row region = region_row(object);
    if (region != missing && name == "farms") {
        write_attribute(*this, object, name, value);
        index_region_farms(region);
        return;
    }
    if (region != missing && name == "seasonal_work_orders")
        regions.seasonal_work_orders[region] = value == missing ? missing : value;
    if (region != missing && (name == "cost_of_living" || name == "food_price" || name == "all_goods_price")) {
        const double amount = source.numeric(value);
        set_region_opening_value(region, name == "cost_of_living" ? RegionOpeningValue::CostOfLiving
            : name == "food_price" ? RegionOpeningValue::FoodPrice : RegionOpeningValue::AllGoodsPrice, amount);
        return;
    }
    if (region != missing && name == "food_economy_version") {
        set_region_food_economy_version(region, !source.is_null(value) && source.numeric(value) == 2);
        return;
    }
    if (actor != missing && name == "calorie_need_kcal") {
        actors.calorie_need_kcal[actor] = source.numeric(value);
        actors.calorie_need_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "work_fatigue") {
        actors.work_fatigue[actor] = source.is_null(value) ? 0 : source.numeric(value);
        actors.work_fatigue_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "subsistence_travel_work") {
        actors.subsistence_travel_work[actor] = source.is_null(value) ? .5 : source.numeric(value);
        return;
    }
    if (actor != missing && name == "subsistence_arrival_turn") {
        actors.subsistence_arrival_turn[actor] = source.is_null(value)
            ? UINT64_MAX : source.integer(value);
        return;
    }
    if (actor != missing && name == "remainingCash") {
        const bool present = !source.is_null(value);
        actors.remaining_cash_present[actor] = present;
        actors.remaining_cash[actor] = present ? source.numeric(value) : 0;
        actors.remaining_cash_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "social_class") {
        const auto label = source.is_null(value) ? std::string_view{} : source.string(value);
        uint8_t social = UnsetSocialClass;
        if (label == "constable") social = ConstableClass;
        else {
            for (uint8_t i = 0; i < actor_social_class_names.size(); ++i)
                if (label == actor_social_class_names[i]) { social = i; break; }
            if (!label.empty() && social == UnsetSocialClass) social = OtherSocialClass;
        }
        actors.social_classes[actor] = social;
        actors.social_class_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "primary_livelihood") {
        actors.has_primary_livelihood[actor] = value != missing && !source.is_null(value);
        actors.primary_livelihood_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "destination_region") {
        actors.destination_regions[actor] = value == missing || source.is_null(value)
            ? missing : region_row(resolve(value));
        actors.destination_region_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "trade_good") {
        const bool present = value != missing && !source.is_null(value);
        Row label = missing;
        if (present) {
            if (source.nodes[value].tag == 's') label = value;
            else if (source.nodes[value].tag == 'o') label = source.field(resolve(value), "name");
        }
        actors.trade_good_ids[actor] = label == missing ? missing : commodity_id(source.string(label));
        actors.trade_good_values[actor] = present ? value : source.add_null();
        actors.trade_good_present[actor] = present;
        actors.trade_good_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "hungry_steps") {
        actors.hungry_steps[actor] = source.is_null(value) ? 0 : source.numeric(value);
        actors.hungry_steps_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "food_levied_this_turn") {
        actors.food_levied_this_turn[actor] = source.is_null(value) ? 0 : source.numeric(value);
        actors.food_levied_floating[actor] = value != missing && source.nodes[value].tag == 'd';
        actors.food_turn_state_dirty[actor] |= 1;
        return;
    }
    if (actor != missing && name == "food_levy_cap_this_turn") {
        actors.food_levy_cap_present[actor] = value != missing && !source.is_null(value);
        actors.food_levy_cap_this_turn[actor] = actors.food_levy_cap_present[actor] ? source.numeric(value) : 0;
        actors.food_turn_state_dirty[actor] |= 2;
        return;
    }
    if (actor != missing && name == "food_aid_received_this_turn") {
        actors.food_aid_received_this_turn[actor] = source.is_null(value) ? 0 : source.numeric(value);
        actors.food_aid_received_floating[actor] = value != missing && source.nodes[value].tag == 'd';
        actors.food_turn_state_dirty[actor] |= 4;
        return;
    }
    if (actor != missing && name == "retained_earnings") {
        actors.retained_earnings[actor] = source.is_null(value) ? 0 : source.numeric(value);
        actors.retained_earnings_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "food_purchased") {
        actors.food_purchased[actor] = value == missing || source.is_null(value) ? 0 : source.numeric(value);
        actors.food_purchased_dirty[actor] = 1;
        return;
    }
    if (actor != missing && name == "employer") {
        Row employer = missing;
        if (!source.is_null(value)) {
            employer = actor_row(resolve(value));
            if (employer == missing) throw std::runtime_error("Employer outside world actor table");
        }
        actors.employers[actor] = employer;
        actors.employee_order[actor] = employer == missing ? UINT64_MAX : actors.next_employee_order++;
        actors.employee_index_dirty = true;
        actors.actor_state_dirty[actor] |= 1 << 6;
        return;
    }
    const uint8_t dirty = dirty_for_name(name);
    if (actor != missing && dirty) {
        const bool enabled = boolean_value(source, value);
        if (name == "alive") actors.alive[actor] = enabled;
        else {
            const uint8_t role = role_for_name(name);
            if (enabled) actors.role_flags[actor] |= role;
            else actors.role_flags[actor] &= static_cast<uint8_t>(~role);
        }
        actors.actor_state_dirty[actor] |= dirty;
        return;
    }
    write_attribute(*this, object, name, value);
}

void World::set_actor_cash(Row actor, double value, bool floating) {
    actors.cash.at(actor) = value;
    actors.cash_floating.at(actor) = floating;
}

void World::change_actor_cash(Row actor, double amount) {
    actors.cash.at(actor) += amount;
    actors.cash_floating.at(actor) = 1;
}

double World::region_opening_value(Row region, RegionOpeningValue field) const {
    switch (field) {
        case RegionOpeningValue::CostOfLiving: return regions.cost_of_living.at(region);
        case RegionOpeningValue::FoodPrice: return regions.food_price.at(region);
        case RegionOpeningValue::AllGoodsPrice: return regions.all_goods_price.at(region);
    }
    throw std::out_of_range("Invalid region opening value");
}

double World::region_cpi(Row region) const {
    if (region == missing || region >= regions.objects.size()) return 1.0;
    auto price_of = [&](std::string_view name, double fallback) -> double {
        const Row gid = commodity_id(name);
        if (gid == missing) return fallback;
        const Row rec = region_recipe(region, gid);
        if (rec == missing) return fallback;
        const Row pn = dictionary_find(rec, "price");
        return (pn != missing && !source.is_null(pn)) ? std::max(0.01, source.numeric(pn)) : fallback;
    };
    // Geometric-mean (Cobb-Douglas) CPI: 1.0 at baseline, immune to single-luxury-shortage hijacking
    // Weights: 50% food, 25% wood, 15% furniture, 10% cloth (or 55/28/17 without cloth)
    const double rf = price_of("food", 1.0) / 1.0;
    const double rw = price_of("wood", 1.12) / 1.12;
    const double rfu = price_of("furniture", 28.0) / 28.0;
    const Row cloth_id = commodity_id("cloth");
    double cpi = 1.0;
    if (cloth_id != missing && region_recipe(region, cloth_id) != missing) {
        const double rc = price_of("cloth", 20.0) / 20.0;
        cpi = std::pow(rf, 0.50) * std::pow(rw, 0.25) * std::pow(rfu, 0.15) * std::pow(rc, 0.10);
    } else {
        cpi = std::pow(rf, 0.55) * std::pow(rw, 0.28) * std::pow(rfu, 0.17);
    }
    return std::max(0.05, cpi);
}

void World::set_region_opening_value(Row region, RegionOpeningValue field, double value) {
    switch (field) {
        case RegionOpeningValue::CostOfLiving:
            regions.cost_of_living.at(region) = value;
            regions.opening_price_dirty.at(region) |= 1;
            return;
        case RegionOpeningValue::FoodPrice:
            regions.food_price.at(region) = value;
            regions.opening_price_dirty.at(region) |= 2;
            return;
        case RegionOpeningValue::AllGoodsPrice:
            regions.all_goods_price.at(region) = value;
            regions.opening_price_dirty.at(region) |= 4;
            return;
    }
    throw std::out_of_range("Invalid region opening value");
}

void World::flush_region_opening_values_to_graph() {
    static constexpr std::array<std::string_view, 3> names{"cost_of_living", "food_price", "all_goods_price"};
    for (Row region = 0; region < regions.objects.size(); ++region) {
        const uint8_t dirty = regions.opening_price_dirty[region];
        if (!dirty) continue;
        for (uint8_t i = 0; i < 3; ++i) {
            if (!(dirty & (1 << i))) continue;
            Row* cell = i == 0 ? &regions.cost_of_living_cells[region]
                : i == 1 ? &regions.food_price_cells[region] : &regions.all_goods_price_cells[region];
            const double value = i == 0 ? regions.cost_of_living[region]
                : i == 1 ? regions.food_price[region] : regions.all_goods_price[region];
            if (*cell == missing) {
                write_attribute(*this, regions.objects[region], names[i], source.add_number(value));
                *cell = attribute(regions.objects[region], names[i]);
            } else source.set_number(*cell, value);
        }
        regions.opening_price_dirty[region] = 0;
    }
}
void World::set_region_food_economy_version(Row region, bool initialized) {
    regions.food_economy_v2.at(region) = initialized;
    regions.food_economy_version_dirty.at(region) = 1;
}
void World::flush_region_food_economy_version_to_graph() {
    for (Row region = 0; region < regions.objects.size(); ++region) {
        if (!regions.food_economy_version_dirty[region]) continue;
        Row& cell = regions.food_economy_version_cells[region];
        const int64_t value = regions.food_economy_v2[region] ? 2 : 0;
        if (cell == missing) {
            cell = source.add_integer(value);
            write_attribute(*this, regions.objects[region], "food_economy_version", cell);
        } else source.set_integer(cell, value);
        regions.food_economy_version_dirty[region] = 0;
    }
}
void World::flush_actor_flags_to_graph() {
    static constexpr std::array<std::pair<std::string_view, uint8_t>, 6> fields{{
        {"is_corporation", CorporationRole}, {"is_government", GovernmentRole},
        {"is_trader", TraderRole}, {"is_lord", LordRole},
        {"is_native_child", NativeChildRole}, {"alive", 0}
    }};
    for (Row actor = 0; actor < actors.objects.size(); ++actor) {
        const uint8_t dirty = actors.actor_state_dirty[actor];
        if (!dirty) continue;
        for (size_t i = 0; i < fields.size(); ++i) {
            if (!(dirty & (1 << i))) continue;
            const auto [name, role] = fields[i];
            const bool value = i == 5 ? actors.alive[actor] != 0 : (actors.role_flags[actor] & role) != 0;
            write_attribute(*this, actors.objects[actor], name, source.add_boolean(value));
        }
        if (dirty & (1 << 6)) {
            Row employer = actors.employers[actor] == missing
                ? source.add_null() : reference(actors.objects.at(actors.employers[actor]));
            write_attribute(*this, actors.objects[actor], "employer", employer);
        }
        actors.actor_state_dirty[actor] = 0;
    }
    for (Row employer = 0; employer < actors.objects.size(); ++employer) {
        Row list = attribute(actors.objects[employer], "employees");
        if (list == missing || source.is_null(list)) {
            list = new_list({});
            write_attribute(*this, actors.objects[employer], "employees", list);
        }
        const Row items = source.field(resolve(list), "items");
        std::vector<Row> references;
        const size_t count = employee_count(employer);
        references.reserve(count);
        for (size_t i = 0; i < count; ++i)
            references.push_back(reference(actors.objects[employee_at(employer, i)]));
        source.replace_children(items, references);
    }
}
namespace {
void flush_cached_number(World& world, std::string_view name, std::vector<double>& values,
                         std::vector<Row>& cells, std::vector<uint8_t>& dirty) {
    for (Row actor = 0; actor < dirty.size(); ++actor) {
        if (!dirty[actor]) continue;
        Row& cell = cells[actor];
        if (cell == missing) {
            const Row node = world.source.add_number(values[actor]);
            write_attribute(world, world.actors.objects[actor], name, node);
            cell = node;
        } else {
            world.source.set_number(cell, values[actor]);
        }
        dirty[actor] = 0;
    }
}
}
void World::flush_actor_calorie_needs_to_graph() {
    flush_cached_number(*this, "calorie_need_kcal", actors.calorie_need_kcal,
                        actors.calorie_need_cells, actors.calorie_need_dirty);
}
void World::flush_actor_work_fatigue_to_graph() {
    flush_cached_number(*this, "work_fatigue", actors.work_fatigue,
                        actors.work_fatigue_cells, actors.work_fatigue_dirty);
}
void World::flush_actor_remaining_cash_to_graph() {
    for (Row actor = 0; actor < actors.remaining_cash_dirty.size(); ++actor) {
        if (!actors.remaining_cash_dirty[actor]) continue;
        Row& cell = actors.remaining_cash_cells[actor];
        if (!actors.remaining_cash_present[actor]) {
            const Row value = source.add_null();
            write_attribute(*this, actors.objects[actor], "remainingCash", value);
            cell = value;
        } else if (cell == missing) {
            const Row value = source.add_number(actors.remaining_cash[actor]);
            write_attribute(*this, actors.objects[actor], "remainingCash", value);
            cell = value;
        } else source.set_number(cell, actors.remaining_cash[actor]);
        actors.remaining_cash_dirty[actor] = 0;
    }
}
void World::flush_actor_social_classes_to_graph() {
    for (Row actor = 0; actor < actors.social_class_dirty.size(); ++actor) {
        if (!actors.social_class_dirty[actor]) continue;
        const uint8_t value = actors.social_classes[actor];
        if (value < actor_social_class_names.size())
            write_attribute(*this, actors.objects[actor], "social_class", source.add_text(actor_social_class_names[value]));
        else if (value == ConstableClass)
            write_attribute(*this, actors.objects[actor], "social_class", source.add_text("constable"));
        else if (value == OtherSocialClass)
            write_attribute(*this, actors.objects[actor], "social_class", source.add_text("other"));
        else
            write_attribute(*this, actors.objects[actor], "social_class", source.add_null());
        actors.social_class_dirty[actor] = 0;
    }
}
void World::flush_actor_primary_livelihood_to_graph() {
    for (Row actor = 0; actor < actors.primary_livelihood_dirty.size(); ++actor) {
        if (!actors.primary_livelihood_dirty[actor]) continue;
        const Row value = actors.has_primary_livelihood[actor]
            ? field(actors.objects[actor], "output") : source.add_null();
        write_attribute(*this, actors.objects[actor], "primary_livelihood", value);
        actors.primary_livelihood_dirty[actor] = 0;
    }
}
void World::flush_actor_destinations_to_graph() {
    for (Row actor = 0; actor < actors.destination_region_dirty.size(); ++actor) {
        if (!actors.destination_region_dirty[actor]) continue;
        const Row destination = actors.destination_regions[actor];
        const Row value = destination == missing ? source.add_null()
            : reference(regions.objects.at(destination));
        write_attribute(*this, actors.objects[actor], "destination_region", value);
        actors.destination_region_dirty[actor] = 0;
    }
}
void World::flush_actor_trade_goods_to_graph() {
    for (Row actor = 0; actor < actors.trade_good_dirty.size(); ++actor) {
        if (!actors.trade_good_dirty[actor]) continue;
        write_attribute(*this, actors.objects[actor], "trade_good", actors.trade_good_values[actor]);
        actors.trade_good_dirty[actor] = 0;
    }
}
void World::flush_actor_hunger_to_graph() {
    flush_cached_number(*this, "hungry_steps", actors.hungry_steps,
                        actors.hungry_steps_cells, actors.hungry_steps_dirty);
}
void World::reset_actor_food_levies() {
    for (Row actor = 0; actor < actors.food_turn_state_dirty.size(); ++actor) {
        actors.food_levied_this_turn[actor] = 0;
        actors.food_levied_floating[actor] = 0;
        actors.food_levy_cap_this_turn[actor] = 0;
        actors.food_levy_cap_present[actor] = 0;
        actors.food_turn_state_dirty[actor] |= 3;
    }
}
void World::flush_actor_food_turn_state_to_graph() {
    for (Row actor = 0; actor < actors.food_turn_state_dirty.size(); ++actor) {
        const uint8_t dirty = actors.food_turn_state_dirty[actor];
        if (!dirty) continue;
        auto number = [&](uint8_t bit, std::string_view name, Row& cell, double value, bool floating) {
            if (!(dirty & bit)) return;
            if (cell == missing) {
                const Row node = floating ? source.add_number(value) : source.add_integer(int64_t(value));
                write_attribute(*this, actors.objects[actor], name, node);
                cell = attribute(actors.objects[actor], name);
            } else if (floating) source.set_number(cell, value);
            else source.set_integer(cell, int64_t(value));
        };
        number(1, "food_levied_this_turn", actors.food_levied_cells[actor],
               actors.food_levied_this_turn[actor], actors.food_levied_floating[actor]);
        if (dirty & 2) {
            if (!actors.food_levy_cap_present[actor]) {
                const Row node = source.add_null();
                write_attribute(*this, actors.objects[actor], "food_levy_cap_this_turn", node);
                actors.food_levy_cap_cells[actor] = attribute(actors.objects[actor], "food_levy_cap_this_turn");
            } else number(2, "food_levy_cap_this_turn", actors.food_levy_cap_cells[actor],
                          actors.food_levy_cap_this_turn[actor], true);
        }
        number(4, "food_aid_received_this_turn", actors.food_aid_received_cells[actor],
               actors.food_aid_received_this_turn[actor], actors.food_aid_received_floating[actor]);
        actors.food_turn_state_dirty[actor] = 0;
    }
}
void World::flush_actor_retained_earnings_to_graph() {
    for (Row actor = 0; actor < actors.retained_earnings_dirty.size(); ++actor) {
        if (!actors.retained_earnings_dirty[actor]) continue;
        const Row cell = attribute(actors.objects[actor], "retained_earnings");
        if (cell == missing) {
            write_attribute(*this, actors.objects[actor], "retained_earnings",
                            source.add_number(actors.retained_earnings[actor]));
        } else source.set_number(cell, actors.retained_earnings[actor]);
        actors.retained_earnings_dirty[actor] = 0;
    }
}
void World::reset_actor_food_purchased() {
    for (Row actor = 0; actor < actors.food_purchased_dirty.size(); ++actor) {
        actors.food_purchased[actor] = 0;
        actors.food_purchased_dirty[actor] = 1;
    }
}
void World::flush_actor_food_purchased_to_graph() {
    for (Row actor = 0; actor < actors.food_purchased_dirty.size(); ++actor) {
        if (!actors.food_purchased_dirty[actor]) continue;
        const Row cell = attribute(actors.objects[actor], "food_purchased");
        if (cell == missing)
            write_attribute(*this, actors.objects[actor], "food_purchased", source.add_integer(int64_t(actors.food_purchased[actor])));
        else source.set_integer(cell, int64_t(actors.food_purchased[actor]));
        actors.food_purchased_dirty[actor] = 0;
    }
}
void World::flush_actor_graph_columns() {
    flush_actor_flags_to_graph();
    flush_actor_calorie_needs_to_graph();
    flush_actor_work_fatigue_to_graph();
    flush_actor_remaining_cash_to_graph();
    flush_wallets_to_graph();
    flush_actor_trade_inventory_to_graph();
    flush_actor_inventory_to_graph();
    flush_actor_cost_basis_to_graph();
}
}
