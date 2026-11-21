#pragma once
#include "world.hpp"
#include "trace_writer.hpp"

namespace coc {
// Operating income and costs are separate, as in the Python account reducer.
class MarketResults {
public:
    explicit MarketResults(const World& world);
    void append_actor(const World& world, Row actor);
    void begin();
    void sale(const World& world, Row buyer, Row seller, double buyer_payment, double seller_receipt,
              bool charge_buyer = false, bool imported = false);
    void public_income(Row seller, double receipt);
    void expense(Row actor, double amount);
    std::pair<bool, double> recent(Row actor) const;
    void seal(World& world, Row region, uint64_t turn, RecordWriter* evidence = nullptr);
    int64_t loss_turns(Row actor) const { return credit_loss_turns.at(actor); }
    void save(World& world);
private:
    std::vector<double> income, costs;
    std::vector<uint8_t> company;
    std::vector<std::vector<std::pair<uint64_t, double>>> history;
    std::vector<int64_t> credit_loss_turns;
    std::vector<uint64_t> credit_result_turn;
    std::vector<uint8_t> has_credit_result, credit_state_dirty;
};
}
