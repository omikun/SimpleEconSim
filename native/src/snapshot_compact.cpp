#include "snapshot.hpp"
#include <algorithm>
#include <stdexcept>
#include <unordered_set>

namespace coc {
size_t Snapshot::compact_graph_objects() {
    Row graph = field(field(field(root, "state"), "graph"), "objects");
    if (nodes.at(graph).tag != 'l') throw std::runtime_error("Expected object table");

    const size_t count = nodes[graph].count;
    std::vector<Row> objects(count), remap(count, missing), pending;
    for (Row id = 0; id < count; ++id) {
        objects[id] = child(graph, id);
        if (integer(field(objects[id], "id")) != id)
            throw std::runtime_error("Invalid object table identity during compaction");
    }

    auto visit_references = [&](Row start, bool skip_table, auto&& visit_references_ref) -> void {
        std::vector<Row> stack{start};
        std::unordered_set<Row> visited;
        while (!stack.empty()) {
            Row row = stack.back();
            stack.pop_back();
            if (skip_table && row == graph) continue;
            if (!visited.insert(row).second) continue;
            const auto& node = nodes.at(row);
            if (node.tag != 'l' && node.tag != 'o') continue;
            if (node.tag == 'o' && node.count == 2 && string(child(row, 0)) == "ref") {
                uint64_t target = integer(child(row, 1));
                if (target >= count) throw std::runtime_error("Dangling object reference during compaction");
                visit_references_ref(target);
                continue;
            }
            for (uint32_t i = 0; i < node.count; ++i) stack.push_back(child(row, i));
        }
    };
    auto retain = [&](uint64_t id) {
        if (remap[id] == missing) {
            remap[id] = 0; // Mark before following cycles.
            pending.push_back(static_cast<Row>(id));
        }
    };
    visit_references(root, true, retain);
    for (size_t next = 0; next < pending.size(); ++next)
        visit_references(objects[pending[next]], false, retain);

    std::vector<Row> compacted;
    compacted.reserve(pending.size());
    for (Row id = 0; id < count; ++id) {
        if (remap[id] == missing) continue;
        remap[id] = compacted.size();
        compacted.push_back(objects[id]);
    }

    std::unordered_set<Row> rewritten;
    std::vector<std::pair<Row, Row>> reference_nodes;
    auto rewrite_references = [&](Row start, bool skip_table) {
        std::vector<Row> stack{start};
        while (!stack.empty()) {
            Row row = stack.back();
            stack.pop_back();
            if (skip_table && row == graph) continue;
            if (!rewritten.insert(row).second) continue;
            const auto& node = nodes.at(row);
            if (node.tag != 'l' && node.tag != 'o') continue;
            if (node.tag == 'o' && node.count == 2 && string(child(row, 0)) == "ref") {
                Row id_node = child(row, 1);
                Row old_id = static_cast<Row>(integer(id_node));
                if (old_id >= remap.size() || remap[old_id] == missing)
                    throw std::runtime_error("Unretained object reference during compaction");
                reference_nodes.emplace_back(row, old_id);
                continue;
            }
            for (uint32_t i = 0; i < node.count; ++i) stack.push_back(child(row, i));
        }
    };
    rewrite_references(root, true);
    for (Row object : compacted) rewrite_references(object, false);
    for (const auto& [reference, old_id] : reference_nodes)
        edges[nodes[reference].start + 1] = add_integer(remap[old_id]);
    for (Row id = 0; id < count; ++id) {
        if (remap[id] != missing)
            put(objects[id], "id", add_integer(remap[id]));
    }
    replace_children(graph, compacted);
    return count - compacted.size();
}
}
