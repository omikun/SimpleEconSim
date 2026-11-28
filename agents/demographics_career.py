"""Coming-of-age entry into the existing household livelihood, plus craft
redirection for landless food-livelihood adults who have no farm and are not
working as unpaid family labor on a parent's farm."""
from goods import Goods


def _landless_craft_target(region, agent, t):
    """If an adult with food livelihood has no farm of their own, is not a
    family farm helper, and has no vacant arable land on their plot, return
    Goods.furniture or Goods.wood based on local relative prices."""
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
    wood_price = float(getattr(region, 'goods', {}).get(Goods.wood, {}).get('price', 1.0)
                       if isinstance(getattr(region, 'goods', None), dict)
                       else getattr(region, 'wood_price', 1.0) or 1.0)
    furn_price = float(getattr(region, 'goods', {}).get(Goods.furniture, {}).get('price', 3.0)
                       if isinstance(getattr(region, 'goods', None), dict)
                       else getattr(region, 'furniture_price', 3.0) or 3.0)
    # Also check recipes if available
    recipes = getattr(region, 'recipes', None)
    if isinstance(recipes, dict):
        if Goods.wood in recipes:
            wood_price = float(getattr(recipes[Goods.wood], 'price', wood_price) or wood_price)
        if Goods.furniture in recipes:
            furn_price = float(getattr(recipes[Goods.furniture], 'price', furn_price) or furn_price)
    if wood_price > 0 and (furn_price / 3.0) > wood_price * 1.15:
        return Goods.furniture
    return Goods.wood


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
