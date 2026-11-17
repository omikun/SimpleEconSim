#include "world.hpp"
#include <stdexcept>

namespace coc {
Row World::dictionary_find(Row object, std::string_view key) const {
    Row entries = source.field(resolve(object), "items");
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row entry = source.child(entries, i);
        Row name = source.child(entry, 0);
        if (source.nodes[name].tag == 's' && source.string(name) == key) return source.child(entry, 1);
    }
    return missing;
}
void World::dictionary_put(Row object, std::string_view key, Row value) {
    Row entries = source.field(resolve(object), "items");
    std::vector<Row> rows;
    for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
        Row entry = source.child(entries, i);
        if (source.string(source.child(entry, 0)) == key) {
            source.edges[source.nodes[entry].start + 1] = value;
            return;
        }
        rows.push_back(entry);
    }
    Row name = source.add_text(key);
    rows.push_back(source.add_collection('l', {name, value}));
    source.replace_children(entries, rows);
    Row keys = source.field(resolve(object), "insertion_keys");
    std::vector<Row> ordered;
    for (uint32_t i = 0; i < source.nodes[keys].count; ++i) ordered.push_back(source.child(keys, i));
    ordered.push_back(name);
    source.replace_children(keys, ordered);
}
Row World::new_list(const std::vector<Row>& values) {
    Row identity = source.add_number(objects.size());
    source.set_integer(identity, objects.size());
    Row object = source.add_collection('o', {});
    source.put(object, "id", identity);
    source.put(object, "type", source.add_text("builtins.list"));
    source.put(object, "items", source.add_collection('l', values));
    objects.push_back(object);
    Row table = source.field(source.field(source.field(source.root, "state"), "graph"), "objects");
    source.append_child(table, object);
    Row reference = source.add_collection('o', {});
    source.put(reference, "ref", identity);
    return reference;
}
Row World::new_dictionary() {
    Row reference = new_list({});
    Row object = resolve(reference);
    source.put(object, "type", source.add_text("builtins.dict"));
    source.put(object, "insertion_keys", source.add_collection('l', {}));
    return reference;
}
Row World::object_of_type(std::string_view type) const {
    Row match = missing;
    for (Row object : objects) {
        if (source.string(source.field(object, "type")) == type) {
            if (match != missing) throw std::runtime_error("Ambiguous singleton type");
            match = object;
        }
    }
    if (match == missing) throw std::runtime_error("Missing singleton type");
    return match;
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
    Row value = attribute(object, name);
    if (value == missing) return false;
    const auto& node = source.nodes[value];
    if (node.tag == 'n' || node.tag == 'f') return false;
    if (node.tag == 't') return true;
    if (node.tag == 's') return !source.string(value).empty();
    if (node.tag == 'i' || node.tag == 'd') return source.numeric(value) != 0;
    throw std::runtime_error("Unsupported object-valued boolean attribute");
}
void World::set_attribute(Row object, std::string_view name, Row value) {
    // Existing slots and attributes retain their original graph location.
    Row fields = source.field(resolve(object), "fields");
    if (source.find(fields, name) != missing) {
        source.put(fields, name, value);
        return;
    }
    Row extras = source.find(fields, "_extra_attrs");
    if (extras != missing && source.is_null(extras)) {
        extras = new_dictionary();
        source.put(fields, "_extra_attrs", extras);
    }
    if (extras != missing && !source.is_null(extras)) {
        Row entries = source.field(resolve(extras), "items");
        std::vector<Row> rows;
        for (uint32_t i = 0; i < source.nodes[entries].count; ++i) {
            Row entry = source.child(entries, i);
            if (source.string(source.child(entry, 0)) == name) {
                source.edges[source.nodes[entry].start + 1] = value;
                return;
            }
            rows.push_back(entry);
        }
        Row key = source.add_text(name);
        rows.push_back(source.add_collection('l', {key, value}));
        source.replace_children(entries, rows);
        Row keys = source.field(resolve(extras), "insertion_keys");
        std::vector<Row> ordered;
        for (uint32_t i = 0; i < source.nodes[keys].count; ++i) ordered.push_back(source.child(keys, i));
        ordered.push_back(key);
        source.replace_children(keys, ordered);
        return;
    }
    source.put(fields, name, value);
}
}
