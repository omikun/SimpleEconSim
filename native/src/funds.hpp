#pragma once
#include "world.hpp"
#include <unordered_map>

namespace coc {
// Resident cash stays in region-ordered actor columns. Institutional agents
// outside those ranges share one external cash store and stable account IDs.
class Funds {
public:
    explicit Funds(World& world);
    void append_actor(Row actor);
    Row bind(Row object);
    double cash(Row account) const;
    void change(Row account, double amount);
    void save() const;
private:
    struct Account { Row object, actor, cell, external; };
    World& world;
    std::vector<Account> accounts;
    std::vector<double> external_cash;
    std::vector<uint8_t> external_floating;
    std::vector<Row> actor_account_by_object;
    std::unordered_map<Row, Row> by_object;
};
}
