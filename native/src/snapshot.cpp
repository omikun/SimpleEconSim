#include "snapshot.hpp"
#include <charconv>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <istream>
#include <ostream>
#include <stdexcept>

namespace coc {
namespace {
constexpr uint32_t maximum_nodes = 16000000;
constexpr uint32_t maximum_text = 512 * 1024 * 1024;
void require(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}
uint64_t read_bits(std::istream& input, unsigned width) {
    uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) {
        int byte = input.get();
        require(byte != EOF, "Truncated snapshot");
        value |= uint64_t(byte) << (8 * i);
    }
    return value;
}
void write_bits(std::ostream& output, uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i) output.put(char(value >> (8 * i)));
}
}

Snapshot Snapshot::load(std::istream& input) {
    char magic[8];
    input.read(magic, 8);
    require(input.good() && std::memcmp(magic, "COCWORLD", 8) == 0, "Invalid snapshot magic");
    require(read_bits(input, 4) == 1, "Unsupported snapshot version");
    Snapshot result;
    result.root = result.read(input, 0);
    require(input.peek() == EOF, "Trailing snapshot data");
    return result;
}

Row Snapshot::read(std::istream& input, unsigned depth) {
    require(depth <= 128, "Snapshot nesting exceeds limit");
    require(nodes.size() < maximum_nodes, "Snapshot node count exceeds limit");
    int tag = input.get();
    require(tag != EOF, "Truncated snapshot");
    Row row = nodes.size();
    nodes.push_back({char(tag), 0, 0, 0});
    if (tag == 'd') {
        auto bits = read_bits(input, 8);
        double value;
        std::memcpy(&value, &bits, 8);
        require(std::isfinite(value), "Nonfinite numeric node");
        nodes[row].number = value;
    } else if (tag == 's' || tag == 'i') {
        auto size = read_bits(input, 4);
        require(size <= maximum_text && text.size() + size <= maximum_text, "Snapshot text exceeds limit");
        auto start = text.size();
        text.resize(start + size);
        input.read(text.data() + start, size);
        require(bool(input), "Truncated snapshot text");
        nodes[row].start = start;
        nodes[row].count = size;
        if (tag == 'i') {
            auto value = string(row);
            size_t first = !value.empty() && value[0] == '-' ? 1 : 0;
            require(first < value.size(), "Invalid integer");
            for (size_t i = first; i < value.size(); ++i)
                require(value[i] >= '0' && value[i] <= '9', "Invalid integer");
        }
    } else if (tag == 'l' || tag == 'o') {
        auto count = read_bits(input, 4);
        if (tag == 'o') count *= 2;
        require(count <= maximum_nodes - nodes.size(), "Snapshot collection exceeds limit");
        std::vector<Row> children;
        children.reserve(count);
        for (uint64_t i = 0; i < count; ++i) {
            Row item = read(input, depth + 1);
            if (tag == 'o' && i % 2 == 0)
                require(nodes[item].tag == 's', "Object key must be text");
            children.push_back(item);
        }
        nodes[row].start = edges.size();
        nodes[row].count = count;
        nodes[row].capacity = count;
        edges.insert(edges.end(), children.begin(), children.end());
    } else {
        require(tag == 'n' || tag == 't' || tag == 'f', "Unknown snapshot tag");
    }
    return row;
}

Row Snapshot::child(Row row, size_t index) const {
    const auto& node = nodes.at(row);
    if ((node.tag != 'l' && node.tag != 'o') || index >= node.count)
        throw std::runtime_error("Invalid child index row=" + std::to_string(row)
            + " tag=" + std::string(1, node.tag) + " index=" + std::to_string(index)
            + " count=" + std::to_string(node.count));
    return edges.at(node.start + index);
}
std::string_view Snapshot::string(Row row) const {
    const auto& node = nodes.at(row);
    require(node.tag == 's' || node.tag == 'i', "Expected text or decimal integer");
    return std::string_view(text).substr(node.start, node.count);
}
uint64_t Snapshot::integer(Row row) const {
    require(nodes.at(row).tag == 'i', "Expected integer");
    uint64_t result;
    auto value = string(row);
    auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    require(parsed.ec == std::errc() && parsed.ptr == value.data() + value.size(), "Integer out of range");
    return result;
}
double Snapshot::numeric(Row row) const {
    if (nodes.at(row).tag == 'd') return nodes[row].number;
    require(nodes[row].tag == 'i', "Expected number");
    auto value = std::stod(std::string(string(row)));
    require(std::abs(value) <= 9007199254740991.0, "Integer exceeds exact double column range");
    require(std::isfinite(value), "Number out of range");
    return value;
}
bool Snapshot::is_null(Row row) const { return nodes.at(row).tag == 'n'; }
Row Snapshot::field(Row row, std::string_view key) const {
    if (nodes.at(row).tag != 'o')
        throw std::runtime_error("Expected object for field " + std::string(key) + " at node " + std::to_string(row));
    for (uint32_t i = 0; i < nodes[row].count; i += 2)
        if (string(child(row, i)) == key) return child(row, i + 1);
    throw std::runtime_error("Missing snapshot field: " + std::string(key));
}
void Snapshot::save(std::ostream& output) const {
    output.write("COCWORLD", 8);
    write_bits(output, 1, 4);
    write(output, root);
    require(bool(output), "Snapshot write failed");
}
void Snapshot::write(std::ostream& output, Row row) const {
    const auto& node = nodes.at(row);
    output.put(node.tag);
    if (node.tag == 's' || node.tag == 'i') {
        write_bits(output, node.count, 4);
        output.write(text.data() + node.start, node.count);
    } else if (node.tag == 'd') {
        uint64_t bits;
        std::memcpy(&bits, &node.number, 8);
        write_bits(output, bits, 8);
    } else if (node.tag == 'l' || node.tag == 'o') {
        write_bits(output, node.tag == 'o' ? node.count / 2 : node.count, 4);
        for (uint32_t i = 0; i < node.count; ++i) write(output, child(row, i));
    }
}
}
