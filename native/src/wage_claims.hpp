#pragma once
#include "world.hpp"
#include "funds.hpp"

namespace coc::wage_claims {
double detail_number(World& world, Row row, std::string_view name, double fallback = 0);
Row ensure_map(World& world, Row object, std::string_view field);
Row find_value(World& world, Row map, uint64_t id);
void set_value(World& world, Row map, uint64_t id, Row value, bool erase = false);
void set_creditor(World& world, Row actor, uint64_t firm_id, Row firm, bool has_claim);
void reduce_details(World& world, Row firm, uint64_t worker_id, double amount, std::string_view detail_field);
void liquidate_firm_wage_arrears(World& world, Funds& funds, Row region, Row firm_row);
}
