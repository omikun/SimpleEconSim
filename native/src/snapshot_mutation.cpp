#include "snapshot.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace coc {
namespace {
void require(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}
}
Row Snapshot::find(Row row, std::string_view key) const {
    const auto& obj = nodes.at(row);
    require(obj.tag == 'o', "Expected object");
    const Row* entries = edges.data() + obj.start;
    const Node* all_nodes = nodes.data();
    const char* txt = text.data();
    const size_t key_len = key.size();
    for (uint32_t i = 0; i < obj.count; i += 2) {
        const auto& k = all_nodes[entries[i]];
        if (k.count == key_len && std::memcmp(txt + k.start, key.data(), key_len) == 0)
            return entries[i + 1];
    }
    return missing;
}
void Snapshot::set_integer(Row row, int64_t value) {
    auto& node = nodes.at(row);
    node = {};
    node.tag = 'i';
    node.has_int = 1;
    node.int_value = value;
}
void Snapshot::set_number(Row row, double value) {
    require(std::isfinite(value), "Nonfinite mutation");
    auto& node = nodes.at(row);
    node = {};
    node.tag = 'd';
    node.number = value;
}
Row Snapshot::add_number(double value) {
    require(std::isfinite(value), "Nonfinite mutation");
    Row row = nodes.size();
    Node node{};
    node.tag = 'd';
    node.number = value;
    nodes.push_back(node);
    return row;
}
Row Snapshot::add_integer(int64_t value) {
    Row row = nodes.size();
    Node node{};
    node.tag = 'i';
    node.has_int = 1;
    node.int_value = value;
    nodes.push_back(node);
    return row;
}
Row Snapshot::add_null() {
    Row row = nodes.size();
    nodes.push_back({});
    return row;
}
Row Snapshot::add_boolean(bool value) {
    Row row = nodes.size();
    Node node{};
    node.tag = value ? 't' : 'f';
    nodes.push_back(node);
    return row;
}
Row Snapshot::add_text(std::string_view value) {
    // Copy first because value may point inside the growing text arena.
    const uint32_t start = static_cast<uint32_t>(text.size());
    const uint32_t size = static_cast<uint32_t>(value.size());
    if (value.data() >= text.data() && value.data() < text.data() + text.size()) {
        std::string owned(value);
        text.append(owned);
    } else {
        text.append(value.data(), value.size());
    }
    Row row = nodes.size();
    Node node{};
    node.tag = 's';
    node.start = start;
    node.count = size;
    nodes.push_back(node);
    return row;
}
Row Snapshot::add_collection(char tag, const std::vector<Row>& children) {
    Row row = nodes.size();
    Node node{};
    node.tag = tag;
    nodes.push_back(node);
    replace_children(row, children);
    return row;
}
void Snapshot::replace_children(Row row, const std::vector<Row>& children) {
    require(nodes.at(row).tag == 'l' || nodes[row].tag == 'o', "Expected collection");
    if (children.size() > nodes[row].capacity) {
        nodes[row].start = edges.size();
        nodes[row].capacity = std::max<size_t>(children.size(), nodes[row].capacity * 2ULL);
        edges.resize(edges.size() + nodes[row].capacity);
    }
    nodes[row].count = children.size();
    std::copy(children.begin(), children.end(), edges.begin() + nodes[row].start);
}
void Snapshot::append_child(Row row, Row value) {
    auto& node = nodes.at(row);
    require(node.tag == 'l', "Expected sequence");
    if (node.count == node.capacity) {
        const uint32_t old_start = node.start;
        const uint32_t old_count = node.count;
        const uint32_t new_cap = std::max<uint32_t>(old_count + 1, old_count * 2U);
        const uint32_t new_start = static_cast<uint32_t>(edges.size());
        edges.resize(edges.size() + new_cap);
        if (old_count) std::copy_n(edges.data() + old_start, old_count, edges.data() + new_start);
        node.start = new_start;
        node.capacity = new_cap;
    }
    edges[node.start + node.count++] = value;
}
void Snapshot::drop_first_child(Row row) {
    require(nodes.at(row).tag == 'l', "Expected sequence");
    auto& node = nodes[row];
    if (!node.count) return;
    std::move(edges.begin() + node.start + 1, edges.begin() + node.start + node.count,
              edges.begin() + node.start);
    --node.count;
}
void Snapshot::put(Row row, std::string_view key, Row value) {
    require(nodes.at(row).tag == 'o', "Expected object");
    {
        const auto& obj = nodes[row];
        const Row* entries = edges.data() + obj.start;
        const Node* all_nodes = nodes.data();
        const char* txt = text.data();
        const size_t key_len = key.size();
        for (uint32_t i = 0; i < obj.count; i += 2) {
            const auto& k = all_nodes[entries[i]];
            if (k.count == key_len && std::memcmp(txt + k.start, key.data(), key_len) == 0) {
                edges[obj.start + i + 1] = value;
                return;
            }
        }
    }
    const Row key_node = add_text(key);
    auto& node = nodes[row];
    if (node.count + 2 > node.capacity) {
        const uint32_t old_start = node.start;
        const uint32_t old_count = node.count;
        const uint32_t new_cap = std::max<uint32_t>(old_count + 2, old_count * 2U);
        const uint32_t new_start = static_cast<uint32_t>(edges.size());
        edges.resize(edges.size() + new_cap);
        if (old_count) std::copy_n(edges.data() + old_start, old_count, edges.data() + new_start);
        node.start = new_start;
        node.capacity = new_cap;
    }
    edges[node.start + node.count] = key_node;
    edges[node.start + node.count + 1] = value;
    node.count += 2;
}
}
