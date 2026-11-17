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
    uint32_t start = 0;
    uint32_t count = 0;
    double number = 0;
};

class Snapshot {
public:
    std::vector<Node> nodes;
    std::vector<Row> edges;
    std::string text;
    Row root = missing;
    static Snapshot load(std::istream& input);
    void save(std::ostream& output) const;
    Row field(Row object, std::string_view key) const;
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
