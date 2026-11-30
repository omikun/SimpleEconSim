"""Automated economic, production, and population sanity checks with diagnostics."""

from __future__ import annotations

import math
from typing import Any


def longest_zero_run(values: list[float], *, eps: float = 1e-9) -> tuple[int, int | None, int | None]:
    """Return (max_len, start_turn_1based, end_turn_1based) for longest contiguous <= eps run."""
    best_len = 0
    best_start = None
    best_end = None
    cur_len = 0
    cur_start = None
    for idx, v in enumerate(values):
        if float(v or 0.0) <= eps:
            if cur_len == 0:
                cur_start = idx + 1
            cur_len += 1
            if cur_len > best_len:
                best_len = cur_len
                best_start = cur_start
                best_end = idx + 1
        else:
            cur_len = 0
            cur_start = None
    return best_len, best_start, best_end


def summarize_initial_demographics(agents: list[Any], turn: int = 0) -> dict[str, Any]:
    """Summarize age distribution and parent-child linkage for an agent population."""
    people = [
        a for a in agents
        if getattr(a, "alive", True)
        and not getattr(a, "is_corporation", False)
        and not getattr(a, "is_government", False)
        and not getattr(a, "is_charity", False)
    ]
    if not people:
        return {
            "count": 0, "min_age": 0, "max_age": 0, "mean_age": 0.0, "std_age": 0.0,
            "child_count": 0, "orphan_children": 0, "parent_count": 0,
        }
    ages = [max(0.0, float(turn) - float(getattr(a, "birth_round", 0))) for a in people]
    mean_age = sum(ages) / len(ages)
    var_age = sum((x - mean_age) ** 2 for x in ages) / len(ages)
    children = [a for a in people if (float(turn) - float(getattr(a, "birth_round", 0))) < 14.0]
    orphans = [
        c for c in children
        if getattr(c, "parent", None) is None or not getattr(getattr(c, "parent", None), "alive", False)
    ]
    parents = {getattr(c, "parent", None) for c in children if getattr(c, "parent", None) is not None}
    return {
        "count": len(people),
        "min_age": round(min(ages), 1),
        "max_age": round(max(ages), 1),
        "mean_age": round(mean_age, 1),
        "std_age": round(math.sqrt(var_age), 1),
        "child_count": len(children),
        "orphan_children": len(orphans),
        "parent_count": len(parents),
    }


def evaluate_sanity_checks(
    health: dict[str, Any],
    *,
    initial_demo: dict[str, Any] | None = None,
    min_spatial_r: dict[str, float] | None = None,
    max_zero_window: int = 10,
) -> list[dict[str, Any]]:
    """Evaluate economic, production, and population sanity checks with diagnostic messages."""
    series = health.get("series", {})
    meta = health.get("meta", {})
    arb = health.get("arbitrage", {})
    thresholds = {"food": 0.05, "wood": 0.05, "furniture": 0.0}
    if min_spatial_r:
        thresholds.update(min_spatial_r)

    checks: list[dict[str, Any]] = []

    # 1. Total cash conservation (prefers full-graph + foreign wallets when available)
    tc = series.get("total_cash", [])
    w_start = meta.get("full_graph_cash_start")
    w_end = meta.get("full_graph_cash_end")
    if w_start is not None and w_end is not None and float(w_start) > 0:
        fs, fe = float(w_start), float(w_end)
        f_drift = 100.0 * (fe - fs) / max(1.0, abs(fs))
        if fe <= 0.0 or (tc and min(tc) <= 0.0):
            checks.append({
                "id": "total_cash_conservation",
                "category": "economic",
                "status": "fail",
                "metric": f"full-graph ${fs:,.0f} → ${fe:,.0f} ({f_drift:+.1f}%)",
                "explanation": "Conserved base money dropped <= 0. Check bank deduplication or settlement cash leaks.",
            })
        elif abs(f_drift) > 10.0:
            checks.append({
                "id": "total_cash_conservation",
                "category": "economic",
                "status": "warn",
                "metric": f"full-graph ${fs:,.0f} → ${fe:,.0f} ({f_drift:+.1f}%)",
                "explanation": "Full-graph base money (agents + foreign wallets + unique banks) drifted >10%; inspect FX/estate/treasury transfers.",
            })
        else:
            checks.append({
                "id": "total_cash_conservation",
                "category": "economic",
                "status": "pass",
                "metric": f"full-graph ${fs:,.0f} → ${fe:,.0f} ({f_drift:+.1f}%)",
                "explanation": "Full-graph base money (domestic cash + foreign wallets + unique bank equity) is conserved within 10%.",
            })
    elif tc:
        tc_start, tc_end, tc_min = float(tc[0]), float(tc[-1]), float(min(tc))
        drift_pct = (100.0 * (tc_end - tc_start) / max(1.0, abs(tc_start)))
        if tc_min <= 0.0:
            checks.append({
                "id": "total_cash_conservation",
                "category": "economic",
                "status": "fail",
                "metric": f"min ${tc_min:,.0f} (T1 ${tc_start:,.0f} → T{len(tc)} ${tc_end:,.0f})",
                "explanation": (
                    "Conserved base money dropped <= 0. Likely causes: shared national bank "
                    "double-counting in audit aggregation, or uncredited cash destruction in settlement."
                ),
            })
        elif abs(drift_pct) > 30.0:
            checks.append({
                "id": "total_cash_conservation",
                "category": "economic",
                "status": "warn",
                "metric": f"{drift_pct:+.1f}% drift (${tc_start:,.0f} → ${tc_end:,.0f})",
                "explanation": (
                    "Base money drifted >30% over the run. Check foreign-currency wallet accumulation "
                    "(excluded from regional total_cash_log) or cross-border FX/estate leakage."
                ),
            })
        else:
            checks.append({
                "id": "total_cash_conservation",
                "category": "economic",
                "status": "pass",
                "metric": f"${tc_start:,.0f} → ${tc_end:,.0f} ({drift_pct:+.1f}%)",
                "explanation": "Base money stayed positive and within conservation bounds (residual drift is held in foreign trader wallets).",
            })

    # 2. Banking solvency & lending continuity
    loans_iss = series.get("loans_issued", [])
    cap_end = meta.get("bank_capital_end")
    if loans_iss:
        zlen, zstart, zend = longest_zero_run(loans_iss)
        if cap_end is not None and float(cap_end) <= 0.0:
            checks.append({
                "id": "banking_continuity",
                "category": "economic",
                "status": "fail",
                "metric": f"T{len(loans_iss)} bank capital ${float(cap_end):,.0f}",
                "explanation": "Aggregate bank Tier-1 capital turned non-positive; check bad-debt write-downs or seigniorage sweeps.",
            })
        elif zlen >= max_zero_window:
            checks.append({
                "id": "banking_continuity",
                "category": "economic",
                "status": "warn",
                "metric": f"{zlen}-turn lending freeze (T{zstart}–T{zend})",
                "explanation": (
                    f"Zero new loans were issued for {zlen} consecutive turns (T{zstart}–T{zend}). "
                    "Usually caused by bank capital falling below liabilities*(CAR+CCyB) or a Corralito freeze."
                ),
            })
        else:
            checks.append({
                "id": "banking_continuity",
                "category": "economic",
                "status": "pass",
                "metric": f"{int(sum(loans_iss)):,} loans • max zero run {zlen}t",
                "explanation": "Bank credit remained active without prolonged lending freezes.",
            })

    # 3. Spatial arbitrage r checks (with diagnostic explanations if below threshold)
    if arb:
        pop_tr = series.get("pop_trader", [])
        tr_end = int(pop_tr[-1]) if pop_tr else 0
        sc_map = arb.get("spatial_corr_by_good") if isinstance(arb.get("spatial_corr_by_good"), dict) else {}
        imp_map = arb.get("imp_share") if isinstance(arb.get("imp_share"), dict) else {}
        cv_keys = {"food": "cv_food", "wood": "cv_wood", "furniture": "cv_furn"}
        unc_keys = {"food": "unclosed_food", "wood": "unclosed_wood", "furniture": "unclosed_furn"}
        for good, min_r in thresholds.items():
            gdata = arb.get(good) if isinstance(arb.get(good), dict) else None
            if gdata is not None and gdata.get("spatial_r") is not None:
                r_val = float(gdata["spatial_r"])
                cv_val = float(gdata.get("cv_pct", 0.0) or 0.0)
                imp_share = float(gdata.get("import_share_pct", 0.0) or 0.0)
                unclosed = int(gdata.get("unclosed_pairs", 0) or 0)
            elif good in sc_map and sc_map[good] is not None:
                r_val = float(sc_map[good])
                cv_arr = arb.get(cv_keys[good], [])
                unc_arr = arb.get(unc_keys[good], [])
                cv_val = float(cv_arr[-1]) if cv_arr else 0.0
                unclosed = int(unc_arr[-1]) if unc_arr else 0
                imp_share = float((imp_map.get(good) or {}).get("import_pct", 0.0) or 0.0)
            else:
                continue
            if r_val < min_r:
                reasons = []
                if tr_end < 30:
                    reasons.append(f"thin trader pool ({tr_end} traders)")
                if imp_share < 5.0:
                    reasons.append(f"low cross-region import share ({imp_share:.1f}%)")
                if unclosed > 10:
                    reasons.append(f"{unclosed} unclosed neighbor price-spread pairs")
                if good == "furniture" and max(series.get("furn_price", [0])) >= 49.5:
                    reasons.append("furniture hitting $50 price cap compresses regional spreads")
                if not reasons:
                    reasons.append("local supply bottlenecks or transport-cost wedges outpacing arbitrage")
                checks.append({
                    "id": f"spatial_r_{good}",
                    "category": "economic",
                    "status": "warn",
                    "metric": f"{good} r={r_val:+.3f} (< {min_r:+.2f}) • CV {cv_val:.1f}%",
                    "explanation": f"{good.capitalize()} spatial price convergence is below threshold: " + "; ".join(reasons) + ".",
                })
            else:
                checks.append({
                    "id": f"spatial_r_{good}",
                    "category": "economic",
                    "status": "pass",
                    "metric": f"{good} r={r_val:+.3f} • CV {cv_val:.1f}% • imp {imp_share:.1f}%",
                    "explanation": f"{good.capitalize()} inter-regional arbitrage exceeds the {min_r:+.2f} threshold.",
                })

    # 3b. Global scarcity checks (physical supply vs end-user/input use, plus order-book S/D)
    gs_meta = meta.get("global_scarcity") if isinstance(meta.get("global_scarcity"), dict) else {}
    for good, sup_key, dem_key in (
        ("food", "food_supply", "food_demand"),
        ("wood", "wood_supply", "wood_demand"),
        ("furniture", "furn_supply", "furn_demand"),
    ):
        ginfo = gs_meta.get(good) if isinstance(gs_meta.get(good), dict) else None
        phys_sup = None
        phys_use = None
        if ginfo is not None:
            tot_sup = float(ginfo.get("total_supply", 0.0) or 0.0)
            tot_dem = float(ginfo.get("total_demand", 0.0) or 0.0)
            surplus_tiles = int(ginfo.get("surplus_tiles", 0) or 0)
            total_tiles = int(ginfo.get("total_tiles", 0) or 0)
            if ginfo.get("physical_supply") is not None and ginfo.get("physical_use") is not None:
                phys_sup = float(ginfo["physical_supply"])
                phys_use = float(ginfo["physical_use"])
        else:
            s_arr = series.get(sup_key, [])
            d_arr = series.get(dem_key, [])
            if not s_arr or not d_arr:
                continue
            tot_sup = float(sum(s_arr))
            tot_dem = float(sum(d_arr))
            surplus_tiles = None
            total_tiles = None
        if tot_dem <= 0.0 and not (phys_use and phys_use > 0.0):
            continue
        book_ratio = tot_sup / max(1.0, tot_dem) if tot_dem > 0.0 else 1.0
        tile_note = f" • {surplus_tiles}/{total_tiles} book-surplus tiles" if total_tiles else ""
        if phys_sup is not None and phys_use is not None and phys_use > 0.0:
            phys_ratio = phys_sup / phys_use
            metric_str = f"{good} phys {phys_ratio:.2f}× (prod {phys_sup:,.0f} vs use {phys_use:,.0f}) • book {book_ratio:.2f}×{tile_note}"
            if phys_ratio < 1.0:
                status = "fail" if phys_ratio < 0.85 else "warn"
                checks.append({
                    "id": f"global_scarcity_{good}",
                    "category": "production",
                    "status": status,
                    "metric": metric_str,
                    "explanation": (
                        f"Physical {good} scarcity detected (production < end-user + input demand); "
                        "expand resource-rich biomes, base yield, or producer labor."
                    ),
                })
            else:
                book_note = (
                    f" Order-book S/D ({book_ratio:.2f}×) is below 1.0 due to active trader export bidding."
                    if book_ratio < 1.0 else ""
                )
                checks.append({
                    "id": f"global_scarcity_{good}",
                    "category": "production",
                    "status": "pass",
                    "metric": metric_str,
                    "explanation": f"Physical {good} output exceeds end-user/input demand (no map-wide physical scarcity).{book_note}",
                })
        else:
            if book_ratio < 1.0:
                status = "fail" if book_ratio < 0.65 else "warn"
                cause = (
                    "No tile has a net local surplus (structural global shortage — boost biome terrain richness or base output)."
                    if surplus_tiles == 0 else
                    "Global supply falls short of aggregate demand across tiles; expand resource-rich biomes or producer capacity."
                )
                checks.append({
                    "id": f"global_scarcity_{good}",
                    "category": "production",
                    "status": status,
                    "metric": f"{good} S/D={book_ratio:.2f}× (sup {tot_sup:,.0f} vs dem {tot_dem:,.0f}){tile_note}",
                    "explanation": f"Global {good} scarcity detected (supply < demand): {cause}",
                })
            else:
                checks.append({
                    "id": f"global_scarcity_{good}",
                    "category": "production",
                    "status": "pass",
                    "metric": f"{good} S/D={book_ratio:.2f}× (sup {tot_sup:,.0f} vs dem {tot_dem:,.0f}){tile_note}",
                    "explanation": f"Global {good} supply exceeds aggregate demand (no map-wide scarcity).",
                })

    # 4. Price stability (no runaway hyperinflation)
    price_issues = []
    for label, key in (("food", "food_price"), ("wood", "wood_price"), ("furniture", "furn_price")):
        arr = series.get(key, [])
        if arr and arr[0] > 0:
            mult = max(arr) / max(0.01, arr[0])
            cap_turns = sum(1 for p in arr if p >= 49.5)
            if mult > 25.0:
                price_issues.append(f"{label} spiked {mult:.1f}x")
            elif cap_turns >= 20:
                price_issues.append(f"{label} pinned at $50 cap for {cap_turns} turns")
    if price_issues:
        checks.append({
            "id": "price_stability",
            "category": "economic",
            "status": "warn",
            "metric": "; ".join(price_issues),
            "explanation": "Severe price escalation or cap pinning detected. Enable anti-inflation monetary tightening or expand supply/imports.",
        })
    elif series.get("wood_price"):
        wp = series["wood_price"]
        fp = series.get("food_price", [1.0])
        checks.append({
            "id": "price_stability",
            "category": "economic",
            "status": "pass",
            "metric": f"food ${fp[0]:.2f}→${fp[-1]:.2f} • wood ${wp[0]:.2f}→${wp[-1]:.2f}",
            "explanation": "Commodity prices stayed within stability bounds without runaway hyperinflation.",
        })

    # 5. Production continuity (no 10-turn zero-production stalls)
    prod_stalls = []
    for label, key, limit in (
        ("food", "food_prod", max_zero_window + 1),  # 10-turn seasonal harvest cycle allows up to 9-10 zero turns between harvests
        ("wood", "wood_prod", max_zero_window),
        ("furniture", "furn_prod", max_zero_window),
    ):
        arr = series.get(key, [])
        if arr:
            zlen, zstart, zend = longest_zero_run(arr)
            if zlen >= limit:
                prod_stalls.append(f"{label} stalled {zlen}t (T{zstart}–T{zend})")
    if prod_stalls:
        checks.append({
            "id": "production_continuity",
            "category": "production",
            "status": "fail",
            "metric": "; ".join(prod_stalls),
            "explanation": "One or more core goods stopped producing for >=10 turns. Check input shortages, labor allocation, or profession collapse.",
        })
    elif series.get("food_prod"):
        checks.append({
            "id": "production_continuity",
            "category": "production",
            "status": "pass",
            "metric": f"food {sum(series['food_prod']):,.0f} • wood {sum(series.get('wood_prod', [])):,.0f} • furn {sum(series.get('furn_prod', [])):,.0f}",
            "explanation": "Food, wood, and furniture production remained continuous with no prolonged stalls.",
        })

    # 6. Demographic continuity: no 10-turn zero-birth periods
    births = series.get("births", [])
    if births:
        zlen, zstart, zend = longest_zero_run(births)
        if zlen >= max_zero_window:
            checks.append({
                "id": "zero_birth_window",
                "category": "population",
                "status": "fail",
                "metric": f"{zlen}-turn zero-birth drought (T{zstart}–T{zend})",
                "explanation": (
                    f"Zero births occurred for {zlen} consecutive turns (T{zstart}–T{zend}). "
                    "Check adult food reserves, fertility gates, or synchronized reproduction cooldowns."
                ),
            })
        else:
            checks.append({
                "id": "zero_birth_window",
                "category": "population",
                "status": "pass",
                "metric": f"{int(sum(births)):,} births • max zero run {zlen}t",
                "explanation": f"No {max_zero_window}-turn zero-birth drought occurred.",
            })

    # 7. Demographic continuity: no 10-turn zero-death periods
    deaths = series.get("deaths_total", [])
    if deaths:
        zlen, zstart, zend = longest_zero_run(deaths)
        if zlen >= max_zero_window:
            checks.append({
                "id": "zero_death_window",
                "category": "population",
                "status": "fail",
                "metric": f"{zlen}-turn zero-death gap (T{zstart}–T{zend})",
                "explanation": (
                    f"Zero deaths occurred for {zlen} consecutive turns (T{zstart}–T{zend}). "
                    "Often indicates a flat age-0 starting cohort with no elderly mortality or disabled mortality hooks."
                ),
            })
        else:
            checks.append({
                "id": "zero_death_window",
                "category": "population",
                "status": "pass",
                "metric": f"{int(sum(deaths)):,} deaths • max zero run {zlen}t",
                "explanation": f"No {max_zero_window}-turn zero-death gap occurred.",
            })

    # 8. Initial age distribution & parent-child family linkage (no T0 orphans)
    demo_t0 = initial_demo or meta.get("initial_demographics")
    if isinstance(demo_t0, dict) and demo_t0.get("count", 0) > 0:
        orphans = int(demo_t0.get("orphan_children", 0))
        child_cnt = int(demo_t0.get("child_count", 0))
        std_age = float(demo_t0.get("std_age", 0.0))
        min_age = float(demo_t0.get("min_age", 0.0))
        max_age = float(demo_t0.get("max_age", 0.0))
        if orphans > 0 or child_cnt == 0 or std_age < 10.0:
            issues = []
            if std_age < 10.0:
                issues.append(f"narrow age spread (std={std_age:.1f}, range {min_age:.0f}–{max_age:.0f})")
            if child_cnt == 0:
                issues.append("no initial children (<14) at T0")
            if orphans > 0:
                issues.append(f"{orphans}/{child_cnt} initial children have no living parent")
            checks.append({
                "id": "initial_age_and_families",
                "category": "population",
                "status": "fail",
                "metric": "; ".join(issues),
                "explanation": "Initial population should start with a realistic age pyramid and every child linked under a living adult parent.",
            })
        else:
            checks.append({
                "id": "initial_age_and_families",
                "category": "population",
                "status": "pass",
                "metric": f"ages {min_age:.0f}–{max_age:.0f} (std {std_age:.1f}) • {child_cnt} children, 0 orphans",
                "explanation": f"Initial population spans ages {min_age:.0f}–{max_age:.0f} with all {child_cnt} children linked under {demo_t0.get('parent_count', 0)} living parents.",
            })

    return checks
