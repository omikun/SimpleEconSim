# Nation economic inspector

This inspector follows one selected nation's current territory through a complete
100-turn world simulation. The example is United States, hex seed 4243, active
elite planning, normal gameplay flags. Other nations remain in the simulation;
their transactions are shown as rest-of-world counterparties. This particular
nation stays at three tiles; changing membership is supported and tested.

This original recording is now archived intact in
`tmp/nation-inspector-pre-social-20261114`. The expanded money, inequality,
hunger, unrest and family views use a new recording; see
[the social extension results](social_extension/README.md).

## Views

- **Money flows:** directed circular transfers between corporations, individual
  agents, government, banks and charities, with FX/clearing and external legs
  explicit. Select a type, turn or range, then a ribbon or exact-value row.
- **Food journey:** harvests, commons gathering, farm stores, public food,
  charities, household/company stocks, meals, seed and losses. Actual holdings
  and stock-flow checks appear separately from transfers.
- **Industry profits:** costs left, operating income right, grouped by industry.
  Clicking an industry opens its companies. Loan proceeds are shown separately
  and never counted as profit.
- **Debt and credit:** new lending and principal repayment over time; bank-loan,
  bond and wage-arrear stocks; explicit unmatched changes in the debt bridge.
- **Growth and prices:** population, home-wallet cash plus deposits, bank debt,
  food holdings, territory and output valued at initial quotes. Goods price
  histories are separate, with fixed-original versus current-territory samples.
- **Turn timing:** actual step times, callback/collection overhead, sibling
  phases, a separate unobserved control and an extra late-turn profile.
- **Company decisions:** every recorded company turn, actual elite actions,
  conditions immediately before those actions, source-owned planning evidence,
  actual production/receipts/costs, debt and closing staffing/inventory.

One turn/range/currency selection coordinates the views. Company histories are
loaded only when selected and the browser retains at most four histories.
The report can open from a local file without a background simulation or web
server. The web client also links to the same inspector with a read-only API.

## Accounting and interpretation

Cash flows are **gross transfers**, not additions to national income. Loans,
withdrawals and deposits do not count as operating profit. Recognized operating
costs include consumed inputs, wages (cash, scrip or accrued), taxes and interest;
this remains incomplete operating accounting, not audited net profit.

Keep currencies separate. Money stock means resident home-wallet cash plus
bank deposits; foreign-currency wallets are excluded. Bank capital, loan assets
and deposit liabilities are shown separately and are not added again to that
money stock. Shared actors, banks and institutional food stores are counted
once. Banks serving a territory are not apportioned as if each tile owned a
separate bank.

Food units describe physical transfers and holdings, not calorie-weighted
quantities or lot-level provenance back to a particular harvest. Opening food
endowments are labeled separately from production. Seed reservations are claims,
not extra food. Raw and prepared food are combined in the stock summaries.

A residual remains visible when recorded legs do not explain a stock change.
It can reflect missing legacy postings, actor reclassification, changing scope
or a genuine discrepancy. The inspector never invents a balancing flow. The
initial recorder misclassified pre-registration founding transfers as unknown;
this is fixed by resolving new identities against the closing registry while
preserving known roles at settlement. Remaining sector cash/food residuals are
reported, not treated as established new money or destroyed food.

Quantity growth is distinct from price inflation. The first selected turn is
the index base; a zero initial value has no percentage index. Original residents
and original geography are retained separately from current national totals.
Price series are mean recipe/reference quotes, not a transaction-weighted CPI.
Output at common initial quotes includes intermediate goods and is not GDP.

Decision logs focus on the elite/bounded planner and its emitted decision
evidence. Ordinary market and labor results remain visible even when no elite
call occurs. No action, no call and no recorded alternatives are distinct; the
inspector does not manufacture explanations for unrecorded intent.

## Performance investigation

The sequential unobserved 100-turn control measures whole-world stepping,
with native disk tracing disabled and no UI rendering or provider calls.
Do not use the earlier eight-concurrent-audit elapsed times as gameplay latency.
Recorded callbacks and after-step collection are measured separately. Brief
browser layout checks overlapped the observed recording, so use the separate
control for latency. Diagnostic state-comparison reruns are not timing evidence.

The late-turn cProfile sample is one additional turn after the 100-turn boundary.
Its instrumented duration is distorted and cumulative function times overlap.
The principal hotspots are repeated seed-gap, protected-food/food-surplus,
foraging and household-plan calculations, especially during migration. Another
performance pass is warranted, scoped around reusable phase-local observations
with invalidation when cash, food, reservations or rights change. Any such pass
must preserve decisions, balances and gameplay RNG; this work does not change
those game rules or claim an optimization speedup.

The isolated control took **958.14 seconds** over 100 turns: **9.581 seconds
mean, 10.617 median, 15.430 p95 and 16.838 maximum**. The first ten turns
averaged 2.640 seconds; the last ten averaged 10.285 seconds. These timings
cover the full 81-tile world, not just the selected nation's three tiles.
Observer callbacks averaged 0.0133 seconds per turn and after-step collection
0.0165 seconds. They are measured costs, not a claim that concurrent timings
establish exact observer overhead.

## Recorded results

| Measure | Initial | Turn 100 |
| --- | ---: | ---: |
| Population | 283 | 438 (+54.8%) |
| National tiles | 3 | 3 |
| Home-currency cash plus deposits (USD) | 22,615 | 34,456.76 (+52.4%) |
| Bank debt (USD) | 0 | 10,460.70 |
| Bank capital (USD) | 2,000 | 4.71 |
| Mean food quote | 1.00 | 1.635 (+63.5%) |
| Mean wood quote | 1.00 | 7.007 (+600.7%) |
| Mean furniture quote | 25.00 | 12.360 (-50.6%) |

The inspector includes 345 company histories; 338 companies are present in the
nation at turn 100, 306 are closed and 15 have employees. Recorded operating
surplus over the run is +534.14 USD for prepared food and -514.50 USD for
furniture. This incomplete accounting excludes loan proceeds from income.

Only two production-plan decisions were emitted, both for Company 2863 at
turns 90 and 91. It had seven employees and no wood inputs, continued paying
wages and produced nothing in either turn. The decision view exposes these
conditions alongside the planner's evidence and subsequent results. There are
also eight pause-production actions and seven labor-statute petitions. Ordinary
market and labor activity is not counted as elite action.

Remaining unmatched/scope cash movements reach 131.86 USD for a sector in one
turn; the largest food bridge residual is 458 units at turn one. Both are
explicitly displayed. Turn-one food endowments mean initial-to-final food stock
growth should not be interpreted as production growth. See `summary.json` for
exact figures and the two production-plan examples.

## Reproduce

From this checkout with the existing Python environment:

```sh
INSPECTOR_PYTHON=/Users/sli/Code/venv/bin/python
PYTHONHASHSEED=0 "$INSPECTOR_PYTHON" scripts/record_nation_economy.py \
  --seed 4243 --nation 'United States' --mode active --turns 100 \
  --profile --output tmp/nation-inspector
PYTHONHASHSEED=0 "$INSPECTOR_PYTHON" scripts/record_nation_economy.py \
  --seed 4243 --nation 'United States' --mode active --turns 100 \
  --control --output tmp/nation-inspector
"$INSPECTOR_PYTHON" -m client.web.finalize_economic_recording \
  --recordings tmp/nation-inspector --run 4243-active \
  --verification planning/reports/nation_economic_inspector/verification.json \
  --export work/nation-economy
```

Use a fresh output directory for a repeat; existing complete runs are protected
against accidental overwrite. Start an optional read-only viewer with
`"$INSPECTOR_PYTHON" -m client.web.economic_inspector --port 8081`; it constructs no
simulation. The exported `index.html` works offline and requires no server.
Full company files and diagnostic graphs are generated data, not committed
source. The preliminary unresolved recording is retained locally in
`tmp/nation-inspector-v1-unresolved` as failed-attribution evidence.

The checked-in verification proof covers the specific recorded/control hashes
and source signature listed in it; a new run with different hashes needs a new
comparison. For diagnostics, add `--state-output PATH` to each recorder command
and extract canonical object streams with `jq -c '.graph.objects[]' PATH`.
`client.web.inspector_verification.compare_object_streams` compares those streams;
also compare the graph roots and gameplay RNG. The proof for this recording
additionally uses `compare_recorded_data` to check the displayed original against
the diagnostic repeat. This avoids treating a different verification run as
evidence about the displayed data without checking that they agree.

## Verification

All **17 Python tests** pass: ten recorder, four read-only API and three strict
state-comparison tests. A fresh normal-world turn and a separate 20-turn pair
match the complete canonical graph and gameplay RNG.

The full 100-turn diagnostic pair matches **1,166,011 canonical objects**, graph
roots and gameplay RNG after consistently renaming three opaque treaty IDs.
Those IDs use UUID4 outside the seeded gameplay RNG; only three treaty objects
and their three display messages differ in the raw graphs. The comparison keeps
every other field, quantity, relationship and order. Tests reject changed cash,
tariffs, treaty status, dates, references, missing objects and ambiguous treaty
identities. The displayed recording exactly matches the verified repeat for all
100 non-timing turn records and all 345 complete company histories. Raw state
hashes still differ; `verification.json` documents the normalization explicitly.

Final-data browser tests pass at **1440, 393 and 320 pixels**, including all seven
views, lazy company loading, currency/industry filters, turn navigation,
verification messages and overflow checks. Desktop money flows and phone food
flows were also reviewed visually. Tests close their browsers; no simulation
or viewer server is left running. No iOS simulator was launched for this work.
