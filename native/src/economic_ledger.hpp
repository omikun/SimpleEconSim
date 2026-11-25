#pragma once
#include "world.hpp"
#include <initializer_list>
#include <optional>

namespace coc {
struct EconomicEvent {
    std::string_view kind;
    std::optional<uint64_t> turn;
    std::optional<uint64_t> payer, recipient;
    Row good = missing;
    double quantity = 0, amount = 0, debt_credit = 0;
    Row asset = missing, source = missing, currency = missing;
    Row detail = missing;
};

// Appends to the same regional journal the reference uses for account rollups.
uint64_t record_economic_event(World& world, Row region, const EconomicEvent& event);
uint64_t record_cash_transfer_event(World& world, Row region, std::string_view kind,
                                    uint64_t turn, uint64_t payer, uint64_t recipient,
                                    double amount, Row detail);
Row economic_event_detail(World& world,
                          std::initializer_list<std::pair<std::string_view, Row>> fields);
}
