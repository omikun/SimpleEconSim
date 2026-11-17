#include "snapshot.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace coc {
namespace {
void require(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}
}
Row Snapshot::find(Row row, std::string_view key) const {
    require(nodes.at(row).tag == 'o', "Expected object");
    for (uint32_t i = 0; i < nodes[row].count; i += 2)
        if (string(child(row, i)) == key) return child(row, i + 1);
    return missing;
}
void Snapshot::set_integer(Row row, int64_t value) {
    std::string digits = std::to_string(value);
    nodes.at(row) = {'i', uint32_t(text.size()), uint32_t(digits.size()), 0};
    text.append(digits);
}
void Snapshot::set_number(Row row, double value) {
    require(std::isfinite(value), "Nonfinite mutation");
    nodes.at(row) = {'d', 0, 0, value};
}
Row Snapshot::add_number(double value) {
    Row row = nodes.size();
    nodes.push_back({});
    set_number(row, value);
    return row;
}
Row Snapshot::add_integer(int64_t value) {
    Row row = add_null();
    set_integer(row, value);
    return row;
}
Row Snapshot::add_null() {
    Row row = nodes.size();
    nodes.push_back({});
    return row;
}
Row Snapshot::add_boolean(bool value) {
    Row row = nodes.size();
    nodes.push_back({value ? 't' : 'f', 0, 0, 0});
    return row;
}
Row Snapshot::add_text(std::string_view value) {
    // Copy first because value may point inside the growing text arena.
    std::string owned(value);
    Row row = nodes.size();
    nodes.push_back({'s', uint32_t(text.size()), uint32_t(owned.size()), 0});
    text.append(owned);
    return row;
}
Row Snapshot::add_collection(char tag, const std::vector<Row>& children) {
    Row row = nodes.size();
    nodes.push_back({tag, 0, 0, 0});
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
    require(nodes.at(row).tag == 'l', "Expected sequence");
    if (nodes[row].count == nodes[row].capacity) {
        std::vector<Row> children;
        for (uint32_t i = 0; i < nodes[row].count; ++i) children.push_back(child(row, i));
        children.push_back(value);
        replace_children(row, children);
    } else edges[nodes[row].start + nodes[row].count++] = value;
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
    for (uint32_t i = 0; i < nodes[row].count; i += 2) {
        if (string(child(row, i)) == key) {
            edges[nodes[row].start + i + 1] = value;
            return;
        }
    }
    std::vector<Row> children;
    for (uint32_t i = 0; i < nodes[row].count; ++i) children.push_back(child(row, i));
    children.push_back(add_text(key));
    children.push_back(value);
    replace_children(row, children);
}
}
