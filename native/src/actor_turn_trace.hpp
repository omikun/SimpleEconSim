#pragma once
#include "bank_settlement.hpp"
#include "nutrition.hpp"
#include "work_allocation.hpp"
#include "trace_writer.hpp"

namespace coc {
// Compact decision-facing account view. Deliberately omits the detailed
// Python audit statement's transport, inheritance and tax-arrears fields.
class ActorTurnTrace {
public:
    explicit ActorTurnTrace(World& world);
    void append_actor(Row actor);
    void begin(World& world, const BankSettlement& banks, const Nutrition& nutrition, uint64_t turn);
    void save(World& world, const BankSettlement& banks, const Nutrition& nutrition,
              const WorkAllocation& work, uint64_t turn, RecordWriter& evidence);
private:
    struct Start { double cash, deposit, food, company_debt, hunger, reserve; };
    std::vector<Start> opening;
    std::vector<uint8_t> active_at_begin;
    std::vector<Row> outputs;
};
}
