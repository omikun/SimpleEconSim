#pragma once
#include "world.hpp"
#include "trace_writer.hpp"
#include <optional>

namespace coc {
// Runtime view of named cash claims. Balances and settlement clocks stay in
// typed rows during the turn; the imported claim objects remain save handles.
class CashObligations {
public:
    explicit CashObligations(World& world);
    double due_cash(Row actor, uint64_t turn) const;
    Row assess(World& world, Row region, uint64_t debtor_id, uint64_t creditor_id,
               std::string origin, double amount, uint64_t due_turn,
               double interest_rate = 0,
               std::optional<std::string> collateral_plot_id = std::nullopt,
               RecordWriter* evidence = nullptr);
    bool cancel(World& world, Row region, uint64_t obligation_id, uint64_t turn,
                RecordWriter* evidence = nullptr);
    void settle_region(World& world, Row region, uint64_t turn, RecordWriter* evidence = nullptr);
private:
    struct Claim {
        Row object = missing, region = missing, debtor = missing, creditor = missing;
        uint64_t id = 0, debtor_id = 0, creditor_id = 0, due_turn = 0;
        int64_t last_accrued_turn = -1, last_settled_turn = -1;
        double balance = 0, interest_rate = 0;
        std::string origin, status;
        std::optional<std::string> collateral_plot_id;
    };
    std::vector<Claim> claims;
    std::vector<std::vector<Row>> region_claims;
    std::vector<std::vector<Row>> debtor_claims;
};
}
