#pragma once

namespace coc {
struct MarketFundingQuote { double withdrawal, borrowing, capacity, required, available; bool funded; };
// The caller supplies the credit-policy limit after the quoted withdrawal;
// profitability and the loss clock remain the bank policy's responsibility.
MarketFundingQuote market_funding_quote(double cash, double deposits, double target,
                                         double lending_capacity, bool frozen,
                                         double withdrawal_cap);
}
