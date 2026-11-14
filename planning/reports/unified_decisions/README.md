# Unified economic decisions

Implemented on `feature/unified-economic-decisions`. The evaluated runtime is
`c2fc5bd`; subsequent edits update tests and reports only. Main contains the
previous feature's single squash at `d2e7001`, and its original history remains
at `f3397ec`.

## Final 100-turn result

The user chose **company profitability first, with household costs reported**.
The declared profitability criterion passes: a positive mean business index
across all three seeds and across the additional 4246/4247 pair, with zero world
currency violations. Active wins on **two of three seeds**, not every world.

| Seed | Change in company surplus / off sales | Output index | End population active / off | Starvation deaths active / off | Underfed person-turns active / off |
| --- | ---: | ---: | ---: | ---: | ---: |
| 4243 | −0.22823 | 1.00957 | 1,505 / 1,420 | 547 / 608 | 43,114 / 43,458 |
| 4246 | +0.23635 | 1.01823 | 920 / 907 | 1,144 / 1,120 | 54,928 / 54,781 |
| 4247 | +0.07283 | 0.98002 | 959 / 1,002 | 975 / 874 | 52,290 / 51,781 |

Mean business index: **+0.02698**, equivalent to 2.7% of baseline sales under the
normalization below. Additional-pair mean: **+0.15459**. This is **not a 2.7%
increase in net profit**. Across the three worlds, active has 64 additional
starvation deaths, 312 additional underfed person-turns and 55 more people at
the end. Household costs therefore remain material despite the positive
average company result.

[Machine-readable evaluation](release_evaluation.json) includes coverage,
financial diagnostics and final actor groups. The complete paired comparisons
retain each currency's amounts, final financial stocks and all six original
diagnostics: [4243](final_c2fc5bd_seed4243.json),
[4246](final_c2fc5bd_seed4246.json), [4247](final_c2fc5bd_seed4247.json).
Passing the profit-first criterion does not mean all welfare/production checks
pass.

### Method

Each pair ran a full normal 81-tile world for 100 turns in fresh processes, with
identical initial fingerprints, seed, flags, topology, scenario, settings except
mode, and fixed Python source. All eight final runs completed with unchanged
source. The success criterion was recorded before reading the final `af2bbb5`
outcomes, then repeated unchanged for `c2fc5bd` after a journal/receipt fix.
Both revisions produced the same measured economic outcomes.

The business index is `(active recorded commercial operating surplus − off
surplus) / max(1, abs(off sales))` separately in each currency, then equally
weighted across currencies and seeds. Financing proceeds are excluded. Raw
currencies are never added together. The commercial cohort is non-lord
corporations; these results do not independently establish better lord choices.
This is incomplete recorded accounting, not audited net worth. Production uses
common initial local quotes and includes intermediate goods. Later random/event
paths diverge. Three seeds after tuning are a small local replication, not proof
of superiority on arbitrary worlds.

Two additional final **100-turn shadow/off** pairs, seeds 4243/4246, match every
reported turn metric, actor-group balance, violation list and final actor
snapshot exactly. Earlier shadow comparisons at `1c73574` and `af2bbb5` also
match. Shadow remains an observational test mode.

## Changes

* One bank funding quote and lending policy cover deposits, withdrawal effects,
  bank capacity, debt service, expected operating earnings and the loss window.
  Every sealed nonprofitable turn advances the consecutive-loss clock, whether
  borrowing occurs or not. Actual profit resets it; expected profit permits
  recovery credit after 20 losses without resetting actual history. Loans and
  equity never become operating income.
* Production, labor, supply and banking share physical output, funded buyer
  demand and contractual cost observations. Household demand uses actual basket
  reservations. Cash shortage becomes a funding requirement rather than an
  automatic unreachable-state rejection; bank capacity and real rights remain
  constraints.
* The bounded search compares ordinary production, inputs, waiting and dated
  workforce reductions under the same financing rules. One `_active_plans`
  owner commits instructions through existing bank, auction and labor writers.
  Search charges actual expansions and replans when observed market terms change.
* Inputs cannot spend later auction receipts. Payroll, existing debt, named
  obligations and unpaid wages enter the dated comparison. Founding/equity have
  one writer; company purchases and authorized public purchases have explicit
  role boundaries.
* Surplus sales require real offers and willing funded buyers. Transport uses
  the common auction. Unused portfolio allocation, duplicated career policies,
  post-search hold vetoes and legacy transport cash writers are removed.
* Financial statement windows match opening balances; shared rent and remote
  sale receipts are recorded consistently. Estate repayments use deposits
  actually released by the bank, and nonpositive cash cannot create negative
  whole inheritance shares. Bank interest/haircut entries use explicit district
  context. Unrelated journal entries cannot advance production commitments.

## Scope and remaining limits

Search covers supported nonfood production and input supply, with dated
staffing reductions, existing debt and real financing. Seasonal crops, public
programs, politics and other operator families retain specialized policies.
The transformation registry is not an arbitrary callback graph search.

| Seed | Search requests | Requests that expanded | States expanded |
| --- | ---: | ---: | ---: |
| 4243 | 23,372 | 7 | 583 |
| 4246 | 36,954 | 12 | 744 |
| 4247 | 35,769 | 16 | 1,131 |

Most requests are unsupported production/financing or workforce/crop work;
coverage remains narrow. Many companies are closed or unstaffed; final counts
and staffing are retained in the evaluation. Positive aggregate surplus does
not establish that every incorporation or other elite action is sensible.

All observed nonzero cash-statement residuals in the final campaigns belong to
government accounts. They are not hidden or described as fully reconciled:

| Seed / mode | Currency | Nonzero account statements | Sum of absolute residuals |
| --- | --- | ---: | ---: |
| 4243 off (also shadow) | JPY | 1 | 35.00 |
| 4247 active | USD | 12 | 1.16 |
| 4247 off | USD | 17 | 1.29 |

Other final active/off account diagnostics are zero, including private company
statements. World currency conservation checks pass in every turn of every
final run. The explicit bank journal context fix alone does not resolve all
cross-district public-account timing; this remains an accounting follow-up.

The existing default remains **off**. Select the tested active mode with
`--elite-planning-mode active`; configuration remains in the existing
`core/world_config.py`, with no new flag registry.

## Structure after refactoring

Against `d2e7001`, runtime Python excluding tests and audit scripts has 1,186
added and 1,310 removed physical lines: **124 fewer**. Tests and recorded evidence
account for most overall diff growth. Existing auction, tax and journal
settlement functions remain authoritative; this is not a claim that every
legacy function is short.

| Responsibility | File | Lines | Longest function |
| --- | --- | ---: | ---: |
| Bank eligibility/funding | `economy/credit_policy.py` | 185 | 27 |
| Business physical/funded outlook | `economy/firm_economics.py` | 123 | 48 |
| Household operating outlook | `economy/household_economics.py` | 65 | 61 |
| Posted operating income | `economy/operating_accounts.py` | 27 | 24 |
| Company founding/equity | `economy/company_finance.py` | 44 | 27 |
| Dated projection debt service | `economy/elite_plan_finance.py` | 45 | 22 |
| Bounded candidate search | `economy/elite_plan_search.py` | 93 | 61 |
| Live commitment review | `economy/elite_plan_execution.py` | 189 | 43 |
| Transport auction integration | `micro/transport_market.py` | 19 | 15 |

## Controlled cases and tests

[Twenty financing decisions](twenty_financing.json) execute complete turns with
real purchases, loans, output, sales, wages, arrears and obligations. They cover
profitable borrowing, consecutive-loss boundaries, frozen banks, deposits/debt,
phase ordering, work coordination and market constraints. Six finish higher,
eight lower and six tied against ordinary policy, with a total fixture-local
net-asset difference of +64.41565 at manufacturing cost. These are synthetic
coverage cases, not twenty selected wins or a representative economy sample.

[Twenty historical decisions](twenty_historical.json) remain a separate
regression set: nine higher, seven lower and four tied, total fixture-local
net-asset difference +1.84359. Forecasts never write assets. Actual refusals,
losses and forecast errors remain in both artifacts.

The preceding `af2bbb5` targeted regression passed 342 tests. On `c2fc5bd`, 53
focused bank/receipt/account checks and four full checkpoint continuation tests
pass, including normal-world and authored labor/supply fresh-process recovery.
The final expanded regression ran 300 tests: **299 pass, one baseline failure,
zero errors**; details are recorded in the evaluation artifact.
A legacy supply fixture now checks that an unstaffed business declines
speculative inputs; staffed, buyer-backed advance/settlement tests remain.

The expanded regression retains a known labor-offer test failure reproduced on
main `d2e7001`:
`LivelihoodOpportunityTests.test_rejected_top_offer_does_not_hide_funded_lower_offer`.
A separate wilderness module also has pre-existing stale forage/catalog/migration
assertions; its new mortality-context regression passes. No full-repository
green-suite claim is made.

Authored supply/labor 20-turn comparisons at `6a8ad3f` were identical between
modes and currency-clean, but authored ownership policy suppressed planner
choices. These are integration checks, not planner-performance evidence.

## History and reproduction

[Campaign history](campaign_history.json) retains every completed tuning pair,
including losing trials, and incomplete runs with their failure reasons. The
[first complete failed comparison](failed_2df4a6e_seed4243.json) is preserved.
Earlier results belong to their stated revisions, not the final runtime.
Raw observations remain at the local paths recorded in the artifacts; large
compressed logs are not committed.

For each seed, run `scripts/audit_elite_long_run.py` separately with
`--mode active`, `--mode off` and optionally `--mode shadow`, `--turns 100` and
separate `--output` directories. Compare paired directories with
`scripts/compare_economic_campaigns.py`. The final runs additionally used a
read-only wrapper at `/private/tmp/run_unified_final_audit.py` to save full rows
for nonzero cash residuals; it changes no gameplay or RNG state.
