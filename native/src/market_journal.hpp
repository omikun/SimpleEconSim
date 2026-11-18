#pragma once
#include "market_clearing.hpp"
#include <optional>

namespace coc {
struct SalePayment {
    double cash = 0, wallet = 0, government = 0;
    double tariff = 0, rebate = 0;
};

uint64_t record_market_sale(World& world, uint64_t turn, const MarketFill& fill, Row good,
                            Row purpose, const SalePayment& payment, Row source_acquisitions);
void record_public_food_sale(World& world, uint64_t turn, Row seller, std::optional<uint64_t> buyer,
                             Row good, int64_t quantity, double price, bool emergency);
void record_export_purchase(World& world, const MarketFill& fill, Row good, uint64_t sale_id, int64_t quantity);

// Move a quantity of linked acquisition rows out of a live stock pool.
// Unlinked stock still gets its own explicit provenance row.
std::vector<Row> take_acquisition_rows(World& world, Row list, int64_t quantity, Row good = missing);
}
