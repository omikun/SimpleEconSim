#include "funds.hpp"

namespace coc {
Funds::Funds(World& state) : world(state) {
    accounts.reserve(world.actors.ids.size());
    by_object.reserve(world.actors.ids.size());
    actor_account_by_object.resize(world.source.nodes.size(), missing);
    for (Row actor = 0; actor < world.actors.ids.size(); ++actor) {
        Row object = world.actors.objects[actor];
        Row account = accounts.size();
        actor_account_by_object[object] = account;
        by_object.emplace(object, account);
        accounts.push_back({object, actor, world.field(object, "cash"), missing});
    }
}
void Funds::append_actor(Row actor) {
    if (actor >= world.actors.ids.size()) throw std::out_of_range("Invalid actor account slot");
    const Row object = world.actors.objects[actor];
    if (object >= actor_account_by_object.size()) actor_account_by_object.resize(world.source.nodes.size(), missing);
    if (actor_account_by_object[object] != missing) return;
    const Row account = accounts.size();
    actor_account_by_object[object] = account;
    by_object.emplace(object, account);
    accounts.push_back({object, actor, world.field(object, "cash"), missing});
}
Row Funds::bind(Row object) {
    if (object < actor_account_by_object.size() && actor_account_by_object[object] != missing &&
        world.source.nodes[object].tag == 'o') return actor_account_by_object[object];
    object = world.resolve(object);
    if (object >= actor_account_by_object.size()) actor_account_by_object.resize(world.source.nodes.size(), missing);
    if (actor_account_by_object[object] != missing) return actor_account_by_object[object];
    auto found = by_object.find(object);
    if (found != by_object.end()) return found->second;
    Row row = accounts.size();
    Row cell = world.field(object, "cash");
    accounts.push_back({object, missing, cell, Row(external_cash.size())});
    external_cash.push_back(world.source.numeric(cell));
    external_floating.push_back(world.source.nodes[cell].tag == 'd');
    by_object.emplace(object, row);
    return row;
}
double& Funds::cash(Row row) {
    const auto& account = accounts.at(row);
    return account.actor != missing ? world.actors.cash[account.actor] : external_cash[account.external];
}
void Funds::change(Row row, double amount) {
    cash(row) += amount;
    const auto& account = accounts[row];
    if (account.actor != missing) world.actors.cash_floating[account.actor] = 1;
    else external_floating[account.external] = 1;
}
void Funds::save() const {
    for (const auto& account : accounts) {
        bool floating = account.actor != missing ? world.actors.cash_floating[account.actor] : external_floating[account.external];
        double value = account.actor != missing ? world.actors.cash[account.actor] : external_cash[account.external];
        if (account.actor != missing && value != world.actors.cash_imported[account.actor]) floating = true;
        if (floating) world.source.set_number(account.cell, value);
        else world.source.set_integer(account.cell, value);
    }
}
}
