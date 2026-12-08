#pragma once
#include "world.hpp"
#include "trace_writer.hpp"
#include "bank_settlement.hpp"
#include "market_results.hpp"

namespace coc {
class WorkAllocation;
class MarketSales;
class Funds;
class ActorOrder;
class Reproduction;
class OccupationEntry {
public:
    explicit OccupationEntry(World& world);
    void append_actor(const World& world, Row actor);
    void evaluate_firm_contracts(World& world, Row region, uint64_t turn);
    void fund_opening_payroll(World& world, BankSettlement& banks, MarketResults& results,
                              const WorkAllocation& work, const MarketSales& sales,
                              Funds& funds, Row region, uint64_t turn, RecordWriter& evidence);
    void incorporate_firms(World& world, BankSettlement& banks, Funds& funds,
                           ActorOrder& order, Reproduction& reproduction,
                           Row region, uint64_t turn, RecordWriter& evidence);
    void adjust_wages_and_hire(World& world, BankSettlement& banks, Row region, uint64_t turn, RecordWriter& evidence);
    void pay_wages_and_dividends(World& world, BankSettlement& banks, Funds& funds,
                                 Row region, uint64_t turn, RecordWriter& evidence);
    void step_corporate_ma_and_antitrust(World& world, BankSettlement& banks, Funds& funds,
                                         ActorOrder& order, Reproduction& reproduction,
                                         Row region, uint64_t turn, RecordWriter& evidence);
    void enter(World& world, Row actor, uint64_t turn, RecordWriter& evidence);
    void save(World& world);
    bool entered_primary(Row actor) const { return entered.at(actor); }
private:
    struct Entry { Row actor, region; uint64_t turn; std::string old_name, new_name; };
    std::vector<uint8_t> eligible, entered;
    std::vector<std::string> prior;
    std::vector<Entry> events;
};
}
