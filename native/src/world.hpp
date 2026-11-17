#pragma once
#include "snapshot.hpp"

namespace coc {
struct Actors {
    std::vector<uint64_t> ids;
    std::vector<Row> objects;
    std::vector<Row> regions;
    std::vector<Row> employers;
    std::vector<double> cash;
    std::vector<uint8_t> alive;
    std::vector<uint32_t> inventory_offsets{0};
    std::vector<double> inventory;
};
struct Regions {
    std::vector<Row> objects;
    std::vector<Row> banks;
    std::vector<uint32_t> actor_offsets{0};
};

class World {
public:
    explicit World(Snapshot snapshot);
    Snapshot source;
    Actors actors;
    Regions regions;
    std::vector<Row> bank_objects;
    size_t shared_bank_regions = 0;
    Row resolve(Row value) const;
    Row field(Row object, std::string_view name) const;
    Row dictionary(Row object, std::string_view key) const;
private:
    std::vector<Row> objects;
    void validate();
    void index();
};
}
