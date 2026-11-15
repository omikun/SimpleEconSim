# Household food purchasing fixes

Branch: `codex/household-food-purchasing`, based on the verified economic inspector.

## Behavior

Personal food orders now carry `OrderPurpose.CONSUMPTION`. Bid pricing applies
actual cash affordability and nutrition urgency without a resale-profit ceiling,
production-value ceiling or a business plan's cash reserve. Settlement uses the
same purpose when checking cash and delivering purchases: personal goods stay in
ordinary inventory rather than export stock. Production/resale purposes retain
their corresponding ceilings; existing unlabelled inventory callers preserve
their previous pricing behavior.

A household buyer can receive temporary local-currency advances from dependent
members to cover the current meal gap. The amount is bounded by the shared meal
bid allowance and available individual money. Dependents' deposits use the
existing bank withdrawal rules, including freezes. This mechanism uses the
existing `household_food` flag; it introduces no gameplay flag or loan.

Each advance/refund goes through `state_handler.transfer_cash`, with both payer
and recipient in the economic journal and before/after balances in native trace
events. Submitted orders link to their funding events. After clearing, actual
per-order spending determines the dependent charge. The buyer's own funds,
including receipts earned in that auction, pay first; unspent dependent money
returns proportionally to its original owners. A failed or unfilled auction also
returns unused advances. Existing foreign-currency and invalid negative-account
balances are not treated as available local meal funds.

## Responsibilities

- `micro/market_order_purpose.py`: consumption, production and resale intent.
- `micro/household_market.py`: builds meal orders and their source evidence.
- `micro/household_finance.py`: bounded advances, bank access and refunds.
- `micro/region_market.py`: prices and settles orders, tracks exact spending,
  and coordinates the meal auction inside the funding context.
- `micro/food_access.py`: shares the existing 1.75 meal-price allowance.

The funding and order-building modules are 83 and 50 lines. Their extraction
shortens the existing large market module rather than adding another embedded
household policy block.

## Validation

**103 related tests pass**, including 12 new meal-purchasing regressions, market
clearing, food ownership and transfer traces, nutrition, three crop cycles,
currency transfers, owner cash accounting, elite-plan orders and food recovery.
The wage-response test now explicitly sets its initial responsive-wage switch
instead of assuming a particular default.

Both end-to-end trader/family regressions are also run against the unmodified
market implementation: both fail on the baseline and pass with these fixes.

The new regressions cover:

- A funded hungry trader buys and eats despite an unprofitable export route;
  resale and production orders still obey their business price ceilings.
- A guardian with zero cash uses a child's $16 to buy seven food units for $7;
  both people meet calorie needs, the guardian finishes with zero cash, and the
  child retains $9. Total cash is conserved.
- Unfilled/partial orders and exceptions return unused child money.
- Customer savings can fund meals without generating debt; frozen-bank caps
  still apply. Already-fed households, foreign cash and the disabled household
  flag do not create advances.
- Receipts during the auction reduce the dependent share of actual expenses.
  Every cash movement reconciles to the journal, and funding is not income.
- Source traces connect the child's advance to the submitted food order.
- Fractional meal prices preserve nonnegative cash under strict mutation guards.
- A person's closed business does not prevent buying a personal meal.
- Personal purchases use local inventory and personal cash rather than business
  inventory destinations or production reserves.

A fresh normal-world seed-4243 run completes **20 turns**, with source unchanged,
no cash-conservation violations, 3,369 observed personal food purchase results,
and **zero zero-price consumption bids**. It exercises two advances and their
refunds. These are smoke checks and targeted corrections, not a claim that a new
100-turn campaign has better aggregate profitability or nutrition. The saved
100-turn inspector remains the pre-fix baseline.

Three additional checks already fail on the unmodified baseline and remain open:

- Both tests in `tests.test_market_affordability_trace` expect older savings
  withdrawal reasons/causal links. The baseline reproduces the same missing
  `fund_market_bid` event/link; these are separate from the new dependent-funding
  trace, which is checked with a real `RunTrace` and passes.
- `tests.test_state_handler.TestStateMutationHandler.test_strict_mode_rejects_overdraft_nan_and_dead_agent_mutation`
  expects `StateInvariantError`, while physical food inventory rejects the
  negative quantity first with `ValueError`. The underlying handler and food
  inventory code are unchanged.

All simulation/test processes started for this work finish or are closed. No web
server, browser or simulator is needed for these code and settlement checks.
