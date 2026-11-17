#pragma once

namespace coc {
struct AskTerms { double price, scarcity, urgency, multiplier; };
AskTerms market_ask_terms(double reference, double stock, double maximum,
                          double hungry, double lower, double upper);

// Baseline buyer quote, before production, resale, plan and cash ceilings.
double market_base_bid_limit(double reference, double demand_ratio,
                             double hungry, bool household_food);
}
