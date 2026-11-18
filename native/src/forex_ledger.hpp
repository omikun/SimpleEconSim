#pragma once
#include "world.hpp"

namespace coc {
struct FxPayment { double foreign, rate, home; };
void record_fx_match(World& world, Row region, Row desk, uint64_t turn, size_t index,
                     uint64_t buyer, uint64_t seller, const FxPayment& payment);
void record_fx_bank_conversion(World& world, Row region, uint64_t turn, uint64_t actor,
                               std::string_view currency, bool buy, const FxPayment& payment);
void record_fx_home_wallet_conversion(World& world, Row region, uint64_t turn, uint64_t actor,
                                      std::string_view currency, double amount, double before, double after);
}
