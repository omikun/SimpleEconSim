# The Foundry: Native C++ Engine Roadmap & Backlog

> Working backlog for completing the standalone C++17 simulation engine (`native/src/`) on top of `codex/array-runtime`.
> Tracks both **gameplay parity** (wiring the remaining 32 of 48 flags in `core/gameplay_schema.inc`) and **performance / architecture** improvements.

---

## Status Snapshot

- **Completed foundation (R1–R6):**
  - Per-turn `save()` decoupled from runtime stepping + `--no-evidence` CLI sink (`8fa3a41`)
  - Inline `int64_t` in `coc::Node` + zero-allocation hot graph scans & mutations (`de69793`)
  - Consolidated `World::flush_actor_graph_columns()` + `CoreLoop` actor-append hook registry (`426e2d4`)
  - Zero-overhead strong index types (`ActorRow`, `RegionRow`, `BankRow`, etc.) in `index_types.hpp` (`c675af7`)
  - Generated `GameplayFlag` / 64-bit `GameplayFlags` bitmask & table-driven `World::validate()` (`62f6bbb`)
  - Shared `graph_helpers.hpp` + phase-structured `CoreLoop::step()` (`c931904`)
- **Currently wired native flags (16 / 48):**
  `local_market`, `regional_trade`, `forex`, `production`, `household_lifecycle`, `disease`, `trade_epidemic_spread`, `birth_benefits`, `chain_immigration`, `migration`, `frontier_claims`, `household_food`, `wilderness`, `taxation`, `food_spoilage`, `foraging`.

---

## Track A: Gameplay Parity Porting (Remaining 32 Flags)

Follow the established workflow for each cluster: **isolate fixture + gate-off control → composed profile parity → split-resume + save-every-turn check**.

### A1. Labor Market, Wages & Mobility
- [ ] `labor_market` — hiring, firing, firm vacancy matching, and employer-employee contract lifecycle
- [ ] `wages` — wage determination, payroll settlement, and scrip/cash pay modes
- [ ] `wage_quotes` — regional wage quotes & reservation-wage updates
- [ ] `career_mobility` — livelihood switching & training transitions
- [ ] `independent_input_requests` — independent artisan input ordering
- [ ] `workplace_resistance` — strikes, work withholding, and firm-level labor disputes

### A2. Land, Rent, Credit & Corporate Profits
- [ ] `land_rent` — cash rent obligations (currently stubbed in `cash_obligations.cpp:disabled_origin`)
- [ ] `crop_credit` — seasonal agricultural advances & repayment (also stubbed in `cash_obligations.cpp`)
- [ ] `crop_share_tenancy` — sharecropping splits at harvest
- [ ] `profits` — corporate profit distribution, dividends, and retained-earnings policy
- [ ] `feudal_tribute` — lord/tribute levies & transfers

### A3. Migration Completion & Food Logistics
- [ ] Finish fixed-seed `migration` parity: funded local job offers + migration event schema parity
- [ ] `national_food_logistics` — inter-regional public grain transfers
- [ ] `food_relief` — famine relief & public food distribution
- [ ] `workhouse` — poor-relief workhouse entry, labor, and subsistence
- [ ] `abundance` — high-surplus consumption & abundance modifiers

### A4. Public Finance, Projects & Technology
- [ ] `sovereign_bonds` — government bond issuance, coupons, and sovereign default
- [ ] `construction_projects` — public/private infrastructure & building construction
- [ ] `private_technology_adoption` — firm machinery/tech upgrades
- [ ] `innovation` — macro technology discovery & diffusion
- [ ] `elite_planning` — elite investment & planning state

### A5. Politics, Externalities, Diplomacy & Warfare
- [ ] `alienation` — labor alienation & morale tracking
- [ ] `pollution` — industrial/water pollution accumulation & revolt triggers
- [ ] `factions` & `unrest` — political factions, popular unrest, and `popular_resistance`
- [ ] `regime` & `nation_ai` — national policy AI and regime transitions
- [ ] `diplomacy`, `imperialism`, `wars`, `military` — treaties, colonies, mobilization, and combat
- [ ] `scenario_progression` — scripted historical/scenario milestones

### A6. Whole-State, `native_preview` & Journal Completeness
- [ ] Close remaining `native_preview` turn-10+ `market_ledger_totals` window-eviction diff (Python emits extra non-market `economic_events` that push older `spot_sale` rows past the 2000-event cap) and turn-16+ newborn charity/deposit split diff
- [ ] Close remaining canonical-graph observational differences (detailed economic journals, tax calculation traces, full causal event schemas)
- [ ] Native-only world initialization (remove dependency on Python `SimServer` for turn-0 snapshot creation)

---

## Track B: Next Performance & Architecture Passes

### B1. Profile & Eliminate Remaining Hot Graph Lookups
- [ ] Profile `--no-evidence` runs (`pop_mig_imm-100`, `native_preview-100`) with `sample` / Instruments to rank the remaining hot frames
- [ ] Move hottest remaining `world.attribute(...)` / `world.flag(...)` reads in `migration.cpp`, `reproduction.cpp`, `mortality.cpp`, `market_*`, and `core_loop.cpp` into dense SoA columns on `Actors` / `Regions`
- [ ] Avoid per-turn `world.set_attribute(..., "labor_scheduler_last_turn", ...)` graph writes until `save()`
- [ ] Cache `food_good` and common commodity IDs once on `World` instead of repeated `world.commodity_id("food")` hash lookups

### B2. Type Safety & Code Hygiene
- [ ] Roll out `ActorRow`, `RegionRow`, `BankRow`, `FarmRow` (`index_types.hpp`) across subsystem interfaces (`banks`, `households`, `nutrition`, `order`, `reproduction`, `mortality`)
- [ ] Adopt `graph_helpers.hpp` in the remaining ~7 `.cpp` files that still carry local `number()` / `enum_name()` wrappers (`wage_claims.cpp`, `disease_progression.cpp`, `occupation.cpp`, `trade_market_sales.cpp`, `reproduction.cpp`, `machinery_depreciation.cpp`, `farm_opening.cpp`)
- [ ] Consider periodic in-process arena compaction or free-list reuse for very long (>1,000-turn) headless runs
- [ ] Add a lightweight C++ unit-test binary (`native/tests/`) for `Snapshot`, `World`, `GameplayFlags`, and `market_clearing` so C++ regressions are caught in <1s without spinning up Python
