#pragma once
#include "world.hpp"
#include "trace_writer.hpp"

namespace coc {
class OccupationEntry {
public:
    explicit OccupationEntry(World& world);
    void enter(const World& world, Row actor, uint64_t turn, RecordWriter& evidence);
    void save(World& world);
    bool entered_primary(Row actor) const { return entered.at(actor); }
private:
    struct Entry { Row actor; uint64_t turn; std::string old_name, new_name; };
    void append_actor(const World& world, Row actor);
    std::vector<uint8_t> eligible, child, entered;
    std::vector<double> birth, offset;
    std::vector<std::string> outputs, prior;
    std::vector<Entry> events;
};
}
