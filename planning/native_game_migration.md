# Native game migration

Build on `codex/minimal-cpp-sim`. The first executable is a headless C++17 sim that loads one real world once, advances it repeatedly, and writes the observable results. It owns the authoritative mutable state for its lifetime. Python can prepare fixtures, resolve config, and compare results during migration. Ship the full game when both clients can use the native authority and existing worlds can resume through it.

## M0 — Define the all-off workload

Use the versioned `core` profile from `core/world_config.py`. Export the resolved flag names, values, config version, seed, turn, and RNG states. Initially accept only the supported schema with every gate false. Generate a native schema from the central definitions during the build. When config resolution itself moves to C++, keep one schema for both implementations, including scenario overrides and dependency closure.

Use the seed-4243, 81-hex server world as the main workload. Its recorded 32 turns include 922 people, 927 actors, 102,752 stored events and 169,253 expanded events. Existing mean is 203 ms, p95 275 ms. The full-recording baseline is in `planning/reports/minimal_cpp_core/python-core.json`. The 0.5-second target alone is already satisfied in this profile. Measure how much of that budget each enabled feature consumes as the migration advances.

Derive reference inputs **only at turn zero**. Run Python separately to capture ordered phase changes, histories, RNG positions, ledger legs, observations and logical events. Store expected outputs exclusively on the comparator side. Cover a second seed, an empty tile, two settlements sharing a bank, an independent settlement, wilderness, and a stocked household that runs short of food. Include a nonzero deposit and a pending obligation so otherwise idle paths do real work. A first-turn mismatch should identify phase, object ID, field, and expected/actual value.

## M1 — Standalone core implementation

| Increment | Native work | Acceptance |
|---|---|---|
| Load and round-trip | Build a command-line executable and reusable engine library. Import the starting map, goods and recipes, relationships, actor inventories, households, accounts, currencies, institutions, outstanding claims and state needed by always-on rules. Preserve iteration order and shared ownership. | Export the loaded state at turn zero. Compare values, identity references and RNG states. Two tiles using one bank must resolve to one native bank. |
| Open a turn | Port the actual order from the server and world engine. Advance the clock, establish opening food and currency balances, bind treasuries, initialize per-turn actor counters, handle pending state according to the gates, and record opening evidence. | Match the Python opening boundary including nonzero preexisting state. |
| Step a province and its tiles | Follow the province wrapper around the regional opening, production, society, health and closeout phases. Port the reachable all-off branches. These include charitable collection, shared bank closeout, daily consumption, cash/account snapshots, cleanup of employment links and neutral history entries. Follow the separate paths for independent tiles and wilderness. | Match balances, stocks, consumption, applicable RNG draws and per-tile histories after each phase. Shared institutions settle in their original order and frequency. |
| Close the world | Port route/FX history rules, food and currency audits, account sealing, nation histories, trace checkpoint and the server's published turn/revision. Use the existing ledger tolerance for gameplay alerts and a separate exact state comparison for migration. | All 32 turns match. Verify all expanded events, causes, observation periods and checkpoint chains using the current reader. |
| Resume and time | Serialize stable identities, balances, pending operations, phase-independent state and RNG cursors at a completed turn. Reload in a fresh process. Benchmark the release executable, including the recorder. | Restart at turn 16 and compare turns 17–32 to uninterrupted execution. Publish repeatable wall-time results alongside counts and parity evidence. |

An unconditional call is a lead for investigation. Follow it into its implementation to distinguish a real mutation, a disabled branch that publishes a neutral sample, and temporary work that can be eliminated. Resolve ambiguities against Python behavior. In particular, the current core still calls daily food consumption, and FX desks with a disabled market still append samples. Skipping those would change both the simulation and the measured workload.

## Memory layout and execution

- **Identity and placement.** Separate persistent IDs from row indexes. Build ID-to-row maps on import and maintain them at structural changes. Allocate people and firms in contiguous region blocks in reference order. Give shared institutions independent storage. Use compact row indexes for hot relationships with checked capacity and a sentinel for missing links. Rebuild or patch references at explicit movement/deletion boundaries. A moved person keeps their public ID and place in any order-sensitive queue.
- **Choose layout by access pattern.** Scan separate columns for cash, alive status, employer row and similar fields used in bulk. Keep small records together when one rule always reads all their fields. Keep names, explanations, historical event lists and rendering data outside the turn working set. Size optional feature storage when its profile needs it. Measure bytes per actor and the hot working set per region before adding more columns.
- **Inventories and relationships.** Start with compact per-region actor/good arrays for frequently accessed goods and offset-plus-entry lists for sparse holdings. Pick actor-major or good-major order from the owning loop. Keep one authoritative quantity per holding. Store adjacency and employee/household membership as offsets into contiguous row lists. Use rebuildable indexes for repeated reads, with invalidation tied to the mutations that affect them.
- **Loop scheduling.** Resolve the enabled phase list once per run. Walk contiguous rows in canonical order within each phase. Fuse passes only when they read the same version of state and have no intervening observations, RNG calls or writes another actor can see. Keep mutable transactions ordered. Reuse scratch buffers across turns. Reserve from measured high-water marks and measure allocations after startup.
- **Numeric behavior and existing kernels.** Split portable arithmetic and algorithms from CPython adapters. Share ordered accumulation and account reductions first, sparse farm work at production, and the existing native career ranking at career mobility. Keep numeric types, rounding, tie order and reduction order consistent with reference behavior. Disable fast-math and FMA contraction for parity-sensitive arithmetic. Replace Python object identity lookups with stable IDs or rows. Checkpoint each RNG stream and compare draw counts as well as resulting values.
- **Recording and threads.** Capture before/after values and causal IDs at mutation time into reusable typed event buffers. Encode immutable batches, retain their sequence and apply bounded backpressure. Start the engine with one deterministic simulation thread. Later parallelize read-only calculations over disjoint region blocks when measurements justify it. Cross-region operations, shared banks, RNG and event sequence assignment need deterministic ownership and merge order. Bound the writer queue and charge its final drain to elapsed time.

## After core — all 46 gates

Each row is a delivery group. Port and validate individual gates in isolation, then run the cumulative configuration. The groups describe implementation order. The existing central config defines the actual dependencies, including the additional gates enabled by isolated wilderness and trade epidemic spread.

| Order | Gates | First integration proof |
|---|---|---|
| 1. Output and stock | production, independent_input_requests, abundance, foraging, food_spoilage | Run farms, an independent producer, and a firm with and without inputs. Compare physical units, work, receipts and losses. The core seed has zero firms, so include a seeded firm fixture. |
| 2. Household food and population | household_food, household_lifecycle, food_relief, national_food_logistics, wilderness | Track the same units from origin through storage, transfer, consumption or loss. Compare household membership, hunger, births, deaths and wilderness stocks. |
| 3. Markets and institutions | local_market, labor_market, wage_quotes, wages, profits, taxation, land_rent, feudal_tribute, crop_credit, crop_share_tenancy, workhouse | Compare order matching, partial fills, cash legs, deposits, debt, arrears and quantities for competing actors. |
| 4. Business and worker decisions | elite_planning, career_mobility, workplace_resistance, construction_projects, private_technology_adoption | Compare candidate sets, scored decisions, bank eligibility including the consecutive-loss rule, final commitments and the evidence the player sees. |
| 5. Geography and trade | regional_trade, forex, migration, frontier_claims | Follow cargo and people across turn boundaries. Check destination inventories, exchange rates, ownership and stable IDs after relocation. |
| 6. Society and health | alienation, pollution, disease, trade_epidemic_spread, factions, unrest, popular_resistance | Compare exposures, transitions, group memberships and threshold crossings, including shared causes between regions. |
| 7. National and scenario systems | nation_ai, regime, military, wars, diplomacy, innovation, imperialism, sovereign_bonds, scenario_progression | Run authored scenarios with commands, competing national decisions, long-lived treaties/projects and ending conditions. Compare turn-by-turn results and replay. |

## Game integration and cutover

Expose loading, commands, stepping, snapshots, save/restore and event streaming through one native engine API. Adapt the existing server protocol before switching clients, so the desktop and web client can exercise identical commands and snapshots against either backend. Port world generation, scenario initialization and checkpoint import once fixture-based parity is established. Preserve slot-one mapgen geometry and tile identities in rendering acceptance. For a C++ desktop and browser implementation, share rendering/game-view code where practical, with platform-specific input and graphics bindings and a WebAssembly build for the browser. A server-authoritative browser consumes snapshots without running a second economy. Compare representative desktop and iPhone Safari views and interactions, including coastline, tile alignment and touch direction.

Before switching the default, run cumulative feature profiles and the full game on multiple seeds, 100-turn economic runs, fresh-process checkpoint continuation, trace replay and both client flows. Keep explicit backend selection during validation. Retire Python simulation ownership after compatible load, play, record and resume paths pass.

## Performance decision at every milestone

Use the same initial snapshot, actions, feature mask, reference order and full recording for each comparison. Alternate at least three sequential Python/C++ pairs over 32 turns. Measure wall time from the first step through final recorder drain divided by 32. Also report median, p95, max, startup/load, trace bytes/event count, peak RSS, new allocations and actor/region counts. Attribute time to simulation, recording/encoding, I/O waits and synchronization. Collect instrumented profiles separately from acceptance timing. Where host counters are available, sample cache misses and memory bandwidth. Scale population within regions separately from number of regions to identify which access pattern breaks down first.

Aim for **under 500 ms mean per turn with full recording** as features accumulate. Treat p95 and the slowest turns as diagnostics for stalls. If the target is missed, preserve the result, identify the phase responsible, change the layout/algorithm, and repeat the same workload. A passing core run establishes core throughput only. Production and full-game timings need their own measurements.

## First increment delivered

The turn-zero importer, native arena representation, region-ordered actor columns,
shared bank indexes and independent round-trip comparator are implemented in
`native/`. Build and usage instructions are in `native/README.md`. Real-world
proofs cover seeds 4243 and 4246. The format uses the existing canonical semantic
graph and reports its normalization. Native turn integration and checkpoint
continuation are now under validation.

Native mechanisms now implemented include the original MT19937/getrandbits
selection, lazy random cache, shuffled actor consumption, nutrition and hunger
memory, opening climate/cost/age calculations, and shared-bank deposit interest.
Reference checks exercise these independently and in the combined civilian
phase. The native recorder writes reader-compatible compressed/digest-checked
phase evidence. The user
confirmed that all-off must reproduce the current Python side effects exactly.

The integrated native preview now coordinates turn advancement, opening food,
water rights, donations, aid, consumption, adult occupation entry, welfare,
households and provincial bank settlement. Shared institutional cash has one
authoritative registry alongside resident columns. Bank settlement uses the
province's captured pre-shuffle member order. Wealth caches preserve the same
sampling point as Python and survive native checkpoints by public actor ID.
The reference comparator checks two seeds and an enriched loan/deposit/charity
fixture over 32 complete Python turns. Native continuation compares 32 against
16 + fresh-process reload + 16 and snapshots materialized every turn.

This remains M1 integration, not completion. The full reachable-graph audit
explicitly reports outstanding state differences. Core history/accounting,
fiscal debt and pending-state paths, complete game event parity, world closeout
and broader domain fixtures remain. Native phase recording is storage-compatible
but not equivalent to full game recording, so preview times are not performance
acceptance. See `native/README.md` for commands and the precise coverage boundary.

The next increment ports production-off work allocations, social-class
classification and the regional population/hunger/cash/inventory/price/Gini
histories, together with neutral disabled-system samples, actor opening/delta
balances, shared government income sealing and inactive FX samples. Numerical
means preserve Python's exact-rational accumulation rather than rounding a
floating sum first. Reference checks cover 32 turns on both seeds, nonzero
work/health/faction inputs, an empty province seat and fresh-process/repeated-save
continuation. These are additional checked domains; actor journals, food
accounts/audits, remaining fiscal and pending-state paths, remaining histories,
national closeout and complete causal recording still prevent full M1 acceptance.
