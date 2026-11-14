# Money ownership, inequality, hunger, unrest and lineage

The expanded inspector follows United States through the same seed-4243,
100-turn world with active planning. It adds five views to the existing seven.
The country stays at three tiles in this run; the recorder continues to follow
current national membership if territory or residents change.

## Explore

- **Money supply:** select a currency, turn and holder sector. The ring and
  exact holder table show who owns cash, currency wallets and customer deposits.
  A separate world total, model currency audit, bank backing cash, FX pools,
  reserves, capital, loan assets and deposit claims retain their own definitions.
- **Income & wealth:** switch between earned receipts, money, net assets and
  debt. Inspect signed individual percentiles, median, concentration, negative
  balances, social class filters and each person's balance-sheet components.
- **Hunger:** follow calorie deficits and depleted body reserves, compare class
  and tile conditions, select a recorded failed-purchase reason, and inspect
  affected people's actual bids, meal-time cash/deposits, food and intake.
- **Unrest:** inspect energy and actual stages per tile, grievance sources,
  source update/roll evidence, overlapping escalation pressures, legitimacy,
  faction membership and individual striking/revolt states.
- **Wealth & lineage:** rank parent-linked families, inspect generation trees,
  current members' wealth, company and land control, family financial histories,
  actual inheritance and company succession events.

Each view shares turn navigation. Overview trends do not preload person records.
The browser retains at most two social/family detail files and four company
histories. Loaded script elements are removed. Published holder tables omit a
duplicate copy of each person's nutrition and source-event history.

## What the run shows

Customer money in USD rises from **25,003.12 to 34,461.15 (+37.8%)**. The model's
separate conserved-currency audit remains **32,027.00**. Closing ownership is:

| Holder | Cash/wallets plus deposits, USD |
| --- | ---: |
| Individual agents | 22,686.63 |
| Government | 3,818.42 |
| Charities | 6,457.09 |
| Corporations | 1,499.02 |

The bank serving these territories has 4.71 capital, 1,201.21 backing cash,
8,021.84 FX pool, 11,657.20 customer deposit claims and 10,460.70 loan assets in
its native USD. Deposit claims are already attributed to their holders above;
they are not counted again as bank-owned customer money.

The new money definition includes separate FX wallets, including any USD wallet
awaiting conversion to ordinary USD cash. The older Growth view retains its
narrower home-cash-plus-deposits series, which is labeled accordingly. The two
growth percentages therefore have different denominators; no simulation money
was added by this reporting change.

At turn 100 the median personal net assets are **17.13 USD**. **130 of 438**
residents have negative net assets. The top 10% hold **62.2% of positive net
assets**. Net-wealth Gini is deliberately undefined with negative observations;
negative values remain on the percentile curve and in rankings. Earned receipts
have a median of zero at that turn and a Gini of 0.910.

Lord **#105 (agent105-G)** leads individual recorded wealth with **3,601.28 USD**,
including 2,666.37 cash/wallets plus deposits and 934.92 locally valued inventory.
The person holds title to half a tile, shown separately without a fabricated
price. This family leads with **3,580.69 USD** net assets among three living
residents; descendants' debt reduces the family total. There are **180** families
with current living national residents.

**68 of 438 residents (15.5%)** are underfed at turn 100. The worst rate is
**443 of 548 (80.8%) at turn 68**. Across the run, 32.4% of living-resident turns
have a positive calorie deficit. At turn 100, 16 underfed residents have recorded
orders below seller prices and two have orders outbid or stock exhausted; 50
have no recorded failed purchase. Those 50 are not automatically classified as
affordability failures.

For example, **#202 at turn 100** has 94.08 USD cash and 10.61 deposits at the
meal, submits a 15-unit food order with a **zero unit-price limit**, fills none,
and eats nothing despite a lowest seller ask of 0.640. This is evidence of a
bid/access problem in that instance, not evidence that the person lacked cash.
The report does not invent a reason for the zero limit. Another person, #69,
fills a four-unit order but has only 2.899 units left at the meal and a small
remaining deficit: a filled order alone does not prove nutrition was adequate.

All three tiles close turn 100 at energy 10 with a realized `takeover` event.
The grievance diagnostics expose overwork, unemployment, inequality, hunger and,
on r0c3, wage suppression and pollution. These scores are not a direct additive
energy budget: faction weights and caps intervene. The 188 recorded takeover
tile-turn labels over the run are not asserted to be 188 distinct national
revolutions. People inherit their tile's context, while their personal strike
and revolt flags are reported separately.

## Definitions and limits

Money ownership is distinct from wealth, lending and conserved currency.
Bank capital and loan assets are not added to customer money. Currencies are
never silently summed. Negative model cash balances remain visible.

Net assets use money, locally quoted ordinary inventory, recorded cash/wage
claims, remaining bank principal and other captured liabilities, plus positive
book equity in owned living firms. Personal and family distributions do not add
those same corporations again. Land and company control are also shown as
physical titles and IDs. This is incomplete book accounting: land, foreign cargo,
private vouchers, owner-loan receivables and unregistered bank shares are not
assigned an invented valuation. Closed firms can retain book assets without
being profitable or saleable.

Earned receipts include wages, owner salaries, dividends, rent, valued in-kind
crop rents and gross sales. They exclude loan proceeds, principal, deposits,
withdrawals and inheritance. They are neither disposable household income nor
net business profit, and do not claim complete cash-benefit coverage.

Hunger statistics use living residents at the closing boundary. Meal and market
events describe their actual earlier conditions; later aid can change closing
nutrition. People who died or left remain in a separate evidence section rather
than silently changing the denominator. Purchase failures can overlap and do
not form a complete causal allocation of hunger. Low reserves means below 25%
of initial body energy, an analytical indicator rather than a new gameplay rule.

Families follow the model's single parent link to the earliest known ancestor.
They are not assumed to be co-resident households or to pool finances. Known
deceased/nonresident ancestors retain links without receiving current wealth.
Inheritance is counted only when an actual source event was recorded.

## Verification and reproduction

All 100 pre-existing non-timing economic turn records and all 345 company
histories match the prior verified recording exactly. New summary totals are
also checked against each turn's individual holders, population, nutrition and
family histories.

Full-state comparison uses the saved completed unobserved control. Its gameplay
Git trees, starting fingerprint, flags/settings and final gameplay random state
match this recording. Observer implementations differ, so their combined source
signatures are kept separate. The verifier hashes each saved graph against its
own run metadata before comparing every object and graph root. Only declared
opaque treaty IDs and exact references may be consistently renamed.

The previous isolated 100-turn timing control supplies latency (9.581 seconds
mean, 15.430 p95), separately from the saved diagnostic state control. The new
observed step mean is 9.681 seconds; brief browser checks overlapped that run,
so that difference is not an estimate of observer overhead. A redundant new
control was stopped after slowing substantially; its incomplete timings are
excluded, retained locally in `tmp/nation-inspector-social-aborted-control`.

```sh
INSPECTOR_PYTHON=/Users/sli/Code/venv/bin/python
PYTHONHASHSEED=0 "$INSPECTOR_PYTHON" scripts/record_nation_economy.py \
  --seed 4243 --nation 'United States' --mode active --turns 100 \
  --output tmp/nation-inspector-society --state-output /private/tmp/observed.json
# For a fresh paired control, use a separate invocation with --control and
# --state-output /private/tmp/control.json. Existing completed runs are protected.
"$INSPECTOR_PYTHON" -m client.web.verify_economic_recording \
  --recordings tmp/nation-inspector-society --run 4243-active \
  --record-state /private/tmp/observed.json --control-state /private/tmp/control.json \
  --output /private/tmp/verification.json
"$INSPECTOR_PYTHON" -m client.web.finalize_economic_recording \
  --recordings tmp/nation-inspector-society --run 4243-active \
  --verification /private/tmp/verification.json --export work/nation-economy
```

For this completed run, `verification.json` preserves exact hashes, compared Git
trees and graph coverage, while `summary.json` preserves the figures and source
examples above. Full graph and individual-history data remain generated local
artifacts. No gameplay rules were modified.

The expanded data is published at `tmp/nation-inspector` for the client's existing
read-only inspector API, with a source copy at `tmp/nation-inspector-society`.
The previous verified recording and isolated timing control are preserved at
`tmp/nation-inspector-pre-social-20261114`. The finalizer's optional
`--timing-reference PATH/4243-active-control/control.json` retains that independent
latency reference and identifies its provenance in the export.

All **27 Python checks** pass, including a fresh observed/unobserved normal turn,
full-data reconciliation across all 100 turns, lineage aggregation, remaining
principal, source scope, state hashing and verification guards. Published data
also passes reconciliation after holder-history deduplication. All **12 views**
pass browser checks at **1440, 393 and 320 pixels**; new checks include failure
filters, person deep links, lineage loading, signed distributions and bounded
detail caches. Desktop family history and phone unrest layouts were reviewed
visually. Test browsers close on completion; no server or simulator was started,
and the redundant diagnostic process was terminated.
