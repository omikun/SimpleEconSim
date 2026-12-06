"""Era 1-2 Real Technologies & Soil Fertility Replenishment (Phase 2).

Replaces dummy_tech_enabled with 10 historically grounded Era 1-2 technologies
unlocked organically through cumulative regional operational XP (production &
trade volume), prerequisite techs, and local geographic/resource endowments.
"""
from __future__ import annotations

from goods import Goods


ERA1_2_TECHS = (
    {
        'id': 'crop_rotation',
        'era': 1,
        'prereq': None,
        'xp_keys': ('food',),
        'xp_threshold': 3500.0,
        'geo_req': None,
        'multipliers': {'food': 1.10},
        'soil_regen': (0.015, 1.05),
    },
    {
        'id': 'bloomery_iron',
        'era': 1,
        'prereq': None,
        'xp_keys': ('iron_ore', 'iron'),
        'xp_threshold': 250.0,
        'geo_req': 'iron_access',
        'multipliers': {'iron': 1.25, 'tools': 1.25, 'wood': 1.20},
    },
    {
        'id': 'fluvial_watermills',
        'era': 1,
        'prereq': None,
        'xp_keys': ('food', 'wood'),
        'xp_threshold': 4000.0,
        'geo_req': 'river',
        'multipliers': {'food': 1.20, 'wood': 1.35},
    },
    {
        'id': 'selective_livestock_breeding',
        'era': 1,
        'prereq': None,
        'xp_keys': ('wool',),
        'xp_threshold': 300.0,
        'geo_req': 'wool_access',
        'multipliers': {'wool': 1.25},
    },
    {
        'id': 'pottery_wheels_kilns',
        'era': 1,
        'prereq': None,
        'xp_keys': ('porcelain',),
        'xp_threshold': 120.0,
        'geo_req': 'porcelain_access',
        'multipliers': {'porcelain': 1.30},
    },
    {
        'id': 'legume_nitrogen_fixation',
        'era': 2,
        'prereq': 'crop_rotation',
        'xp_keys': ('food',),
        'xp_threshold': 12000.0,
        'geo_req': None,
        'multipliers': {'food': 1.15},
        'soil_regen': (0.030, 1.20),
    },
    {
        'id': 'seed_drills',
        'era': 2,
        'prereq': 'bloomery_iron',
        'xp_keys': ('food', 'tools'),
        'xp_threshold': 14000.0,
        'geo_req': None,
        'multipliers': {'food': 1.25},
    },
    {
        'id': 'mechanized_textiles',
        'era': 2,
        'prereq': 'fluvial_watermills',
        'xp_keys': ('cloth',),
        'xp_threshold': 400.0,
        'geo_req': None,
        'multipliers': {'cloth': 1.40},
    },
    {
        'id': 'turnpikes',
        'era': 2,
        'prereq': None,
        'xp_keys': ('trade',),
        'xp_threshold': 8000.0,
        'geo_req': 'has_neighbors',
        'multipliers': {},
        'transport_capacity': 18.0,
        'max_trade_hops': 3,
    },
    {
        'id': 'canals',
        'era': 2,
        'prereq': 'fluvial_watermills',
        'xp_keys': ('trade',),
        'xp_threshold': 15000.0,
        'geo_req': 'river',
        'multipliers': {},
        'transport_capacity': 30.0,
        'max_trade_hops': 4,
    },
    # ---- Phase 4: Era 3 Industrial Revolution Technologies ----
    {
        'id': 'coal_coking',
        'era': 3,
        'prereq': 'bloomery_iron',
        'xp_keys': ('iron', 'coal'),
        'xp_threshold': 500.0,
        'geo_req': None,
        'multipliers': {'iron': 1.45},
    },
    {
        'id': 'steam_engines',
        'era': 3,
        'prereq': 'coal_coking',
        'xp_keys': ('iron', 'tools'),
        'xp_threshold': 900.0,
        'geo_req': None,
        'multipliers': {'furniture': 1.45, 'tools': 1.35, 'cloth': 1.30},
    },
    {
        'id': 'bessemer_steel',
        'era': 3,
        'prereq': 'coal_coking',
        'xp_keys': ('iron',),
        'xp_threshold': 1200.0,
        'geo_req': None,
        'multipliers': {'iron': 1.50, 'tools': 1.35},
    },
    {
        'id': 'gunpowder_blasting',
        'era': 3,
        'prereq': 'bloomery_iron',
        'xp_keys': ('iron_ore', 'coal', 'nitrates'),
        'xp_threshold': 1000.0,
        'geo_req': None,
        'multipliers': {'iron_ore': 1.40, 'coal': 1.40, 'nitrates': 1.40},
    },
    {
        'id': 'cotton_ginning',
        'era': 3,
        'prereq': None,
        'xp_keys': ('cotton',),
        'xp_threshold': 350.0,
        'geo_req': 'cotton_access',
        'multipliers': {'cotton': 1.40, 'fine_textiles': 1.35},
    },
    {
        'id': 'guano_nitrate_fertilizer',
        'era': 3,
        'prereq': 'legume_nitrogen_fixation',
        'xp_keys': ('food', 'nitrates'),
        'xp_threshold': 24000.0,
        'geo_req': None,
        'multipliers': {'food': 1.35},
        'soil_regen': (0.040, 1.35),
    },
    {
        'id': 'plantation_processing',
        'era': 3,
        'prereq': None,
        'xp_keys': ('sugar', 'tea', 'tobacco'),
        'xp_threshold': 500.0,
        'geo_req': 'plantation_access',
        'multipliers': {'sugar': 1.35, 'rum': 1.35, 'tea': 1.35, 'tobacco': 1.35},
    },
    {
        'id': 'railroads',
        'era': 3,
        'prereq': 'steam_engines',
        'xp_keys': ('trade',),
        'xp_threshold': 28000.0,
        'geo_req': 'has_neighbors',
        'multipliers': {},
        'transport_capacity': 80.0,
        'max_trade_hops': 5,
    },
    # Phase 5: Era 4 Modern Mechanization, Synthetic Nitrogen & Electrification
    {
        'id': 'haber_bosch_nitrogen',
        'era': 4,
        'prereq': 'guano_nitrate_fertilizer',
        'xp_keys': ('food', 'coal', 'nitrates'),
        'xp_threshold': 45000.0,
        'geo_req': None,
        'multipliers': {'food': 1.40, 'cotton': 1.25, 'sugar': 1.25, 'tobacco': 1.25},
        'soil_regen': (0.060, 1.60),
    },
    {
        'id': 'mechanized_harvesting',
        'era': 4,
        'prereq': 'steam_engines',
        'xp_keys': ('food', 'tools', 'iron'),
        'xp_threshold': 38000.0,
        'geo_req': None,
        'multipliers': {'food': 1.40, 'cotton': 1.35, 'sugar': 1.30, 'tea': 1.25, 'tobacco': 1.30},
    },
    {
        'id': 'mechanized_forestry',
        'era': 4,
        'prereq': 'steam_engines',
        'xp_keys': ('wood', 'tools'),
        'xp_threshold': 14000.0,
        'geo_req': None,
        'multipliers': {'wood': 1.50, 'furniture': 1.20},
    },
    {
        'id': 'mechanized_mining',
        'era': 4,
        'prereq': 'gunpowder_blasting',
        'xp_keys': ('iron_ore', 'coal', 'nitrates'),
        'xp_threshold': 4500.0,
        'geo_req': None,
        'multipliers': {'iron_ore': 1.60, 'coal': 1.60, 'nitrates': 1.60},
    },
    {
        'id': 'dynamo_electrification',
        'era': 4,
        'prereq': 'bessemer_steel',
        'xp_keys': ('iron', 'coal', 'tools'),
        'xp_threshold': 6000.0,
        'geo_req': None,
        'multipliers': {
            'furniture': 1.35, 'cloth': 1.35, 'fine_textiles': 1.35,
            'iron': 1.35, 'tools': 1.35, 'rum': 1.35, 'porcelain': 1.35,
        },
    },
    {
        'id': 'continuous_ceramic_kilns',
        'era': 4,
        'prereq': 'pottery_wheels_kilns',
        'xp_keys': ('porcelain', 'coal'),
        'xp_threshold': 1800.0,
        'geo_req': None,
        'multipliers': {'porcelain': 1.50},
    },
)

_PHASE1_GOOD_ENUMS = (
    Goods.food, Goods.wood, Goods.furniture, Goods.wool, Goods.cloth,
    Goods.iron_ore, Goods.iron, Goods.tools, Goods.coal, Goods.porcelain,
    Goods.nitrates, Goods.cotton, Goods.fine_textiles, Goods.sugar, Goods.rum,
    Goods.tea, Goods.tobacco,
)


def _geo_satisfied(region, geo_req: str | None) -> bool:
    if not geo_req:
        return True
    terrain = getattr(region, 'terrain', {}) or {}
    if geo_req == 'river':
        return bool(getattr(region, 'is_river_corridor', False))
    if geo_req == 'has_neighbors':
        return bool(getattr(region, 'neighbors', None))
    if geo_req == 'iron_access':
        return (float(terrain.get(Goods.iron_ore, 0.0)) > 0.0
                or any(getattr(a, 'alive', True) and getattr(a, 'output', None) in (Goods.iron_ore, Goods.iron)
                       for a in (getattr(region, 'agents', ()) or ())))
    if geo_req == 'wool_access':
        return (float(terrain.get(Goods.wool, 0.0)) > 0.0
                or any(getattr(a, 'alive', True) and getattr(a, 'output', None) == Goods.wool
                       for a in (getattr(region, 'agents', ()) or ())))
    if geo_req == 'porcelain_access':
        return float(terrain.get(Goods.porcelain, 0.0)) > 0.0
    if geo_req == 'cotton_access':
        return (float(terrain.get(Goods.cotton, 0.0)) > 0.0
                or any(getattr(a, 'alive', True) and getattr(a, 'output', None) == Goods.cotton
                       for a in (getattr(region, 'agents', ()) or ())))
    if geo_req == 'plantation_access':
        return (any(float(terrain.get(g, 0.0)) > 0.0 for g in (Goods.sugar, Goods.tea, Goods.tobacco))
                or any(getattr(a, 'alive', True) and getattr(a, 'output', None) in (Goods.sugar, Goods.tea, Goods.tobacco)
                       for a in (getattr(region, 'agents', ()) or ())))
    return True


def step_region_era1_2_tech(region, t: int) -> list[str]:
    """Accumulate operational XP, unlock eligible Era 1-2 techs, and apply soil/transport upgrades."""
    if not getattr(region, 'era1_2_tech_enabled', False) or t <= 0 or getattr(region, 'wilderness', False):
        return []

    xp = getattr(region, 'tech_xp', None)
    if not isinstance(xp, dict):
        xp = {}
        region.tech_xp = xp

    prod_log = getattr(region, 'production_log', {}) or {}
    sold_log = getattr(region, 'sold_log', {}) or {}
    trade_delta = 0.0
    for g in _PHASE1_GOOD_ENUMS:
        p_series = prod_log.get(g)
        if p_series:
            xp[g.name] = float(xp.get(g.name, 0.0)) + max(0.0, float(p_series[-1]))
        s_series = sold_log.get(g)
        if s_series:
            trade_delta += max(0.0, float(s_series[-1]))
    xp['trade'] = float(xp.get('trade', 0.0)) + trade_delta

    # Phase 3: Trade-route tech diffusion — connected settled neighbors that already
    # unlocked a technology grant +2.5% of that tech's XP threshold per turn.
    unlocked_preview = set(getattr(region, 'unlocked_techs', ()) or ())
    neighbors = getattr(region, 'neighbors', None) or {}
    if neighbors:
        for spec in ERA1_2_TECHS:
            tid = spec['id']
            if tid in unlocked_preview:
                continue
            prereq = spec['prereq']
            if prereq and prereq not in unlocked_preview:
                continue
            if not _geo_satisfied(region, spec['geo_req']):
                continue
            diffusing_nbrs = sum(
                1 for nbr in neighbors.values()
                if not getattr(nbr, 'wilderness', False)
                and tid in (getattr(nbr, 'unlocked_techs', ()) or ())
            )
            if diffusing_nbrs > 0:
                spill_xp = 0.025 * float(spec['xp_threshold']) * diffusing_nbrs
                primary_key = spec['xp_keys'][0]
                xp[primary_key] = float(xp.get(primary_key, 0.0)) + spill_xp

    unlocked = getattr(region, 'unlocked_techs', None)
    if not isinstance(unlocked, list):
        unlocked = list(unlocked) if unlocked else []
        region.unlocked_techs = unlocked
    unlocked_set = set(unlocked)

    nation = getattr(region, 'owner_nation', None)
    nat_techs = None
    if nation is not None:
        nat_techs = getattr(nation, 'unlocked_techs', None)
        if nat_techs is None:
            nat_techs = set()
            nation.unlocked_techs = nat_techs

    newly_unlocked: list[str] = []
    for spec in ERA1_2_TECHS:
        tid = spec['id']
        if tid in unlocked_set:
            continue
        prereq = spec['prereq']
        if prereq and prereq not in unlocked_set:
            continue
        if not _geo_satisfied(region, spec['geo_req']):
            continue
        total_xp = sum(float(xp.get(k, 0.0)) for k in spec['xp_keys'])
        if total_xp >= float(spec['xp_threshold']):
            unlocked.append(tid)
            unlocked_set.add(tid)
            newly_unlocked.append(tid)
            if isinstance(nat_techs, set):
                nat_techs.add(tid)
            elif isinstance(nat_techs, list) and tid not in nat_techs:
                nat_techs.append(tid)

    # Recompute multiplicative tech_multipliers & transport upgrades when any tech unlocked
    if newly_unlocked:
        tmap = getattr(region, 'tech_multipliers', None)
        if not isinstance(tmap, dict):
            tmap = {}
            region.tech_multipliers = tmap
        mults = {g.name: 1.0 for g in _PHASE1_GOOD_ENUMS}
        best_cap = None
        best_hops = int(getattr(region, 'max_trade_hops', 1) or 1)
        for spec in ERA1_2_TECHS:
            if spec['id'] not in unlocked_set:
                continue
            for gk, mv in spec['multipliers'].items():
                mults[gk] = mults.get(gk, 1.0) * float(mv)
            if 'transport_capacity' in spec:
                best_cap = max(best_cap or 0.0, float(spec['transport_capacity']))
            if 'max_trade_hops' in spec:
                best_hops = max(best_hops, int(spec['max_trade_hops']))
        for gk, mv in mults.items():
            tmap[gk] = round(mv, 4)
        region.tech_level = len(unlocked)
        if 'railroads' in unlocked_set and 'dynamo_electrification' in unlocked_set:
            best_cap = max(best_cap or 0.0, 120.0)
            best_hops = max(best_hops, 6)
        if best_cap is not None and Goods.transport in getattr(region, 'recipes', {}):
            cur_cap = float(region.recipes[Goods.transport].get('capacity', 10.0))
            if best_cap > cur_cap:
                region.recipes[Goods.transport]['capacity'] = best_cap
        if best_hops > int(getattr(region, 'max_trade_hops', 1) or 1):
            region.max_trade_hops = best_hops

    # Soil fertility replenishment from unlocked agronomy techs
    regen_rate, regen_cap = 0.0, 0.0
    if 'haber_bosch_nitrogen' in unlocked_set:
        regen_rate, regen_cap = 0.060, 1.60
    elif 'guano_nitrate_fertilizer' in unlocked_set:
        regen_rate, regen_cap = 0.040, 1.35
    elif 'legume_nitrogen_fixation' in unlocked_set:
        regen_rate, regen_cap = 0.030, 1.20
    elif 'crop_rotation' in unlocked_set:
        regen_rate, regen_cap = 0.015, 1.05
    if regen_rate > 0.0:
        cur_soil = float(getattr(region, 'soil_fertility', 1.0) or 1.0)
        if cur_soil < regen_cap:
            region.soil_fertility = round(min(regen_cap, cur_soil + regen_rate), 4)

    # Phase 3: Commercial NPV capital equipment adoption (every 5 turns)
    if t % 5 == 0 and unlocked_set:
        step_region_npv_capital_adoption(region, t, unlocked_set)

    return newly_unlocked


def _capital_tech_cap_for_good(good_name: str, unlocked_set: set[str]) -> float:
    """Maximum machinery_level supported by unlocked Era 1-4 capital techs for *good_name*."""
    cap = 1.0
    if good_name == 'wood' and ('fluvial_watermills' in unlocked_set or 'bloomery_iron' in unlocked_set):
        cap += 0.5 * (int('fluvial_watermills' in unlocked_set) + int('bloomery_iron' in unlocked_set))
    elif good_name in ('iron', 'tools') and 'bloomery_iron' in unlocked_set:
        cap += 0.5
    elif good_name in ('cloth', 'fine_textiles') and 'mechanized_textiles' in unlocked_set:
        cap += 0.5
    elif good_name == 'porcelain' and 'pottery_wheels_kilns' in unlocked_set:
        cap += 0.5
    elif good_name == 'furniture' and ('fluvial_watermills' in unlocked_set or 'bloomery_iron' in unlocked_set):
        cap += 0.5
    if 'steam_engines' in unlocked_set and good_name not in ('food', 'gov', 'none'):
        cap += 1.0
    if good_name == 'food' and 'mechanized_harvesting' in unlocked_set:
        cap += 1.5
    if good_name == 'wood' and 'mechanized_forestry' in unlocked_set:
        cap += 1.0
    if good_name in ('iron_ore', 'coal', 'nitrates') and 'mechanized_mining' in unlocked_set:
        cap += 1.0
    if good_name == 'porcelain' and 'continuous_ceramic_kilns' in unlocked_set:
        cap += 1.0
    if 'dynamo_electrification' in unlocked_set and good_name not in ('food', 'gov', 'none'):
        cap += 1.0
    return min(4.5, cap)


def step_region_npv_capital_adoption(region, t: int, unlocked_set: set[str] | None = None) -> list[dict]:
    """Scale-invariant NPV evaluation for capital equipment upgrades (double-entry conserved)."""
    if unlocked_set is None:
        unlocked_set = set(getattr(region, 'unlocked_techs', ()) or ())
    if not unlocked_set:
        return []
    recipes = getattr(region, 'recipes', {}) or {}
    wood_p = max(0.5, float(recipes.get(Goods.wood, {}).get('price', 1.0) or 1.0))
    tools_p = max(1.0, float(recipes.get(Goods.tools, {}).get('price', 14.0) or 14.0))
    food_p = max(0.5, float(recipes.get(Goods.food, {}).get('price', 1.0) or 1.0))
    capital_cost = round(6.0 * wood_p + 2.0 * tools_p, 2)

    bank = getattr(region, 'bank', None)
    rate = max(0.01, float(getattr(bank, 'interest_rate', 0.05) or 0.05))
    discount = rate + 0.02
    horizon = 24.0
    annuity = (1.0 - (1.0 + discount) ** (-horizon)) / discount

    gov_agent = getattr(getattr(region, 'gov', None), 'agent', None)
    if gov_agent is None:
        return []

    adopted: list[dict] = []
    agents = getattr(region, 'agents', ()) or ()
    for a in agents:
        if (not getattr(a, 'alive', True) or getattr(a, 'is_government', False)
                or getattr(a, 'is_trader', False) or getattr(a, 'employer', None) is not None):
            continue
        g = getattr(a, 'output', None)
        gname = getattr(g, 'name', '')
        max_mach = _capital_tech_cap_for_good(gname, unlocked_set)
        cur_mach = float(getattr(a, 'machinery_level', 1.0) or 1.0)
        if cur_mach + 0.49 > max_mach:
            continue
        rec = recipes.get(g)
        if not rec:
            continue
        price = max(0.1, float(rec.get('price', 1.0) or 1.0))
        prod = max(1.0, float(rec.get('production', 1.0) or 1.0))
        scale = 1 + len(getattr(a, 'employees', ()) or ())
        est_revenue = price * prod * scale
        extra_rev = est_revenue * 0.25 * 0.65
        reserve = max(6.0 * food_p, 2.0 * float(getattr(a, 'wage', 0.0) or 0.0) * len(getattr(a, 'employees', ()) or ()))
        if float(a.cash) - reserve < capital_cost:
            continue
        npv = extra_rev * annuity - capital_cost
        if npv <= 0.0:
            continue
        # Strict cash-conserving transfer: investor -> local gov/equipment foundry
        a.cash -= capital_cost
        gov_agent.cash += capital_cost
        new_mach = round(min(max_mach, cur_mach + 0.5), 2)
        a.machinery_level = new_mach
        adopted.append({
            'turn': t, 'kind': 'capital_equipment_adopted',
            'actor_id': a.id, 'good': gname,
            'machinery_before': cur_mach, 'machinery_after': new_mach,
            'capital_cost': capital_cost, 'npv': round(npv, 2),
        })
        if len(adopted) >= 3:  # bounded per-turn construction throughput per city
            break
    return adopted
