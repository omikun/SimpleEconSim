"""Coming-of-age entry into the existing household livelihood, plus craft
redirection for landless food-livelihood adults who have no farm and are not
working as unpaid family labor on a parent's farm."""
from goods import Goods


def _youth_uniform(actor_id: int, turn: int) -> float:
    """Deterministic SplitMix64 uniform in [0, 1) matching native occupation.cpp."""
    mask = 0xFFFFFFFFFFFFFFFF
    z = (((int(actor_id) * 0x9E3779B97F4A7C15) & mask)
         ^ ((int(turn) * 0xBF58476D1CE4E5B9) & mask)
         ^ 0x94D049BB133111EB) & mask
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & mask
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & mask
    z = (z ^ (z >> 31)) & mask
    return float(z >> 11) * (1.0 / 9007199254740992.0)


def _effective_family_weight(region) -> float:
    nation = getattr(region, 'owner_nation', None)
    if nation is not None and hasattr(nation, 'effective_family_occupation_weight'):
        return float(nation.effective_family_occupation_weight(region))
    w = 0.50 + float(getattr(region, 'propaganda_occupation_mod', 0.0))
    return max(0.05, min(0.90, w))


def _landless_craft_target(region, agent, t):
    """If an adult with food livelihood has no farm of their own, is not a
    family farm helper, and has no vacant arable land on their plot, return
    the target non-food craft (applying parental occupation weight in Phase 1
    multi-good worlds, and preserving wood/furniture parity in legacy worlds)."""
    if region is None or getattr(region, 'wilderness', False):
        return None
    if getattr(agent, 'is_trader', False) or getattr(agent, 'is_lord', False):
        return None
    if getattr(agent, 'employer', None) is not None:
        return None
    if agent.output != Goods.food:
        return None
    farms = getattr(region, 'farms', {})
    if not farms:
        return None
    farm_operators = {f['operator_id'] for f in farms.values() if f.get('area', 0) > 0}
    if agent.id in farm_operators:
        return None
    from households import is_family_farm_helper
    if is_family_farm_helper(agent, region, t, farm_operators):
        return None
    # Check if assigned plot is commons or has vacant arable land
    plots = getattr(getattr(region, 'tenure', None), 'plots', ())
    assigned_id = getattr(agent, 'assigned_plot_id', None)
    total_area = float(getattr(region, 'agricultural_area', 0))
    for plot in plots:
        if getattr(plot, 'production_type', 'arable') not in ('arable', 'mixed'):
            continue
        if assigned_id == plot.plot_id or agent.id in getattr(plot, 'tenant_ids', ()):
            if getattr(plot.tenure, 'value', '') == 'commons':
                return None
            allocated = sum(f['area'] for f in farms.values() if f['plot_id'] == plot.plot_id)
            if total_area * plot.fraction - allocated > 0.001:
                return None
            break
    terrain = getattr(region, 'terrain', {}) or {}
    phase1_goods = (Goods.wool, Goods.cloth, Goods.iron_ore, Goods.iron, Goods.tools, Goods.coal, Goods.porcelain)
    phase1_world = any(float(terrain.get(g, 0.0)) > 0.0 for g in phase1_goods)
    if not phase1_world:
        wood_price = float(getattr(region, 'goods', {}).get(Goods.wood, {}).get('price', 1.0)
                           if isinstance(getattr(region, 'goods', None), dict)
                           else getattr(region, 'wood_price', 1.0) or 1.0)
        furn_price = float(getattr(region, 'goods', {}).get(Goods.furniture, {}).get('price', 3.0)
                           if isinstance(getattr(region, 'goods', None), dict)
                           else getattr(region, 'furniture_price', 3.0) or 3.0)
        recipes = getattr(region, 'recipes', None)
        if isinstance(recipes, dict):
            if Goods.wood in recipes:
                wood_price = float(recipes[Goods.wood].get('price', wood_price))
            if Goods.furniture in recipes:
                furn_price = float(recipes[Goods.furniture].get('price', furn_price))
        if wood_price > 0 and (furn_price / 3.0) > wood_price * 1.15:
            return Goods.furniture
        return Goods.wood
    recipes = getattr(region, 'recipes', {}) or {}
    agents = getattr(region, 'agents', ()) or ()
    def _has_prod_in(reg, g):
        return any(getattr(a, 'alive', True) and getattr(a, 'output', None) == g for a in (getattr(reg, 'agents', ()) or ()))
    def _has_prod(g):
        return _has_prod_in(region, g)
    def _has_input(in_g, need):
        if in_g is None or _has_prod(in_g):
            return True
        stock = sum(a.inv_get(in_g, 0) for a in agents if getattr(a, 'alive', True))
        if stock >= need:
            return True
        for nbr in (getattr(region, 'neighbors', None) or {}).values():
            if not getattr(nbr, 'wilderness', False) and _has_prod_in(nbr, in_g):
                return True
        return False
    tile_goods = []
    for g in (Goods.wood, Goods.wool, Goods.iron_ore, Goods.coal,
              Goods.nitrates, Goods.cotton, Goods.sugar, Goods.tea, Goods.tobacco):
        if float(terrain.get(g, 0.0)) > 0.0 or _has_prod(g):
            tile_goods.append(g)
    if getattr(region, 'neighbors', None):
        tile_goods.append(Goods.transport)
    for g in (Goods.furniture, Goods.cloth, Goods.iron, Goods.tools, Goods.fine_textiles, Goods.rum):
        rec = recipes.get(g)
        if not rec:
            continue
        num_in = float(rec.get('numInput', 0.0))
        in_g = rec.get('input') if num_in > 0 else None
        if _has_input(in_g, max(1.0, num_in)):
            tile_goods.append(g)
    if float(terrain.get(Goods.porcelain, 0.0)) > 0.0 and Goods.porcelain in recipes and _has_input(Goods.wood, 2.0):
        tile_goods.append(Goods.porcelain)
    if not tile_goods:
        return Goods.wood
    parent = getattr(agent, 'parent', None)
    parent_out = getattr(parent, 'output', None) if parent is not None else None
    if parent_out in tile_goods and _youth_uniform(agent.id, t) < _effective_family_weight(region):
        return parent_out
    best_g, best_score = Goods.wood, -1e9
    for g in tile_goods:
        rec = recipes.get(g)
        if not rec:
            continue
        price = float(rec.get('price', 1.0))
        prod = float(rec.get('production', 1.0))
        num_in = float(rec.get('numInput', 0.0))
        in_cost = 0.0
        if num_in > 0 and rec.get('input') in recipes:
            in_cost = num_in * float(recipes[rec['input']].get('price', 1.0))
        tbonus = max(0.1, float(terrain.get(g, 1.0))) if float(terrain.get(g, 0.0)) > 0.0 else 1.0
        workers = sum(1 for a in agents if getattr(a, 'alive', True) and getattr(a, 'output', None) == g)
        net = (price * prod * tbonus - in_cost) / (1.0 + 0.05 * workers)
        if net > best_score:
            best_score, best_g = net, g
    return best_g


def handle_career_switching(ctx, t, agent, agents,
                            choices_list, bottleneck_weights, number_of_switches):
    """Demographics shares the earlier career decision; redirects landless
    food-livelihood adults to wood/furniture when no farm land is available."""
    region = getattr(ctx, 'source_region', None)
    from labor_choice import career_lifecycle_age, apply_career_switch
    age = career_lifecycle_age(agent, t)
    if (age >= 14
            and not getattr(agent, 'military_unit_id', None)
            and agent.output not in (Goods.none, Goods.gov)):
        target = _landless_craft_target(region, agent, t)
        if target is not None:
            agent.output = target
            apply_career_switch(region, agent, target, t,
                                kind='youth_livelihood_entry' if getattr(agent, 'primary_livelihood', None) is None else 'landless_craft_redirect',
                                reason='landless_craft_redirect',
                                record_class='outcome')
            return 1, number_of_switches + 1
        if getattr(agent, 'primary_livelihood', None) is None:
            apply_career_switch(region, agent, agent.output, t,
                                kind='youth_livelihood_entry', reason='adult_entry',
                                record_class='outcome')
    return 0, number_of_switches
