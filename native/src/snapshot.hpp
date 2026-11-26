#pragma once
#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

namespace coc {
using Row = uint32_t;
constexpr Row missing = UINT32_MAX;

// Cold import graph. Hot simulation columns are materialized once in World.
struct Node {
    char tag = 'n';
    uint8_t has_int = 0;
    uint32_t start = 0;
    uint32_t count = 0;
    uint32_t capacity = 0;
    union {
        double number = 0;
        int64_t int_value;
    };
};

class Snapshot {
public:
    std::vector<Node> nodes;
    std::vector<Row> edges;
    std::string text;
    Row root = missing;
    static Snapshot load(std::istream& input);
    void save(std::ostream& output) const;
    // Drop unreachable graph-table rows and remap internal refs for checkpoints.
    size_t compact_graph_objects();
    Row field(Row object, std::string_view key) const;
    Row find(Row object, std::string_view key) const;
    void set_integer(Row node, int64_t value);
    void set_number(Row node, double value);
    Row add_number(double value);
    Row add_integer(int64_t value);
    Row add_null();
    Row add_boolean(bool value);
    void put(Row object, std::string_view key, Row value);
    Row add_text(std::string_view value);
    Row add_collection(char tag, const std::vector<Row>& children);
    void replace_children(Row collection, const std::vector<Row>& children);
    void append_child(Row collection, Row value);
    void drop_first_child(Row collection);
    Row child(Row node, size_t index) const;
    std::string_view string(Row node) const;
    uint64_t integer(Row node) const;
    double numeric(Row node) const;
    bool is_null(Row node) const;
private:
    Row read(std::istream& input, unsigned depth);
    void write(std::ostream& output, Row node) const;
};
}
