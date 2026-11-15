"""Evidence-backed household earning capacity, separate from hunger utility."""
from goods import Goods
from read_observations import financial_observed


@financial_observed
def operating_outlook(person, region, turn, output=None):
    from food_access import household_demand
    from livelihood_access import due_cash_for, effective_access
    from labor_contract import preview_labor_agreement
    from career_transitions import working_adult
    from economy.market_math import funded_sales
    if not working_adult(person, turn):
        return None
    need = household_demand(person, region, reserve_turns=0)['ordinary']
    food_price = region.recipes[Goods.food]['price']
    costs = need * food_price + due_cash_for(person.id, region, turn)
    employer = getattr(person, 'employer', None)
    if employer is not None and output is None:
        if not employer.alive or getattr(employer, 'pay_mode', 'cash') != 'cash':
            return None
        return preview_labor_agreement(person, employer, turn).pay_rate - costs
    good = person.output if output is None else output
    recipe = region.recipes.get(good, {})
    if not recipe or recipe.get('import_only'):
        return None
    price = recipe.get('price', 0)
    if good == Goods.food:
        from agriculture import farm_return
        value, _ = farm_return(region, person, turn)
        units = value / max(.01, price)
        kept = min(need, units)
        demand = funded_sales(region, person, good, turn, price)[0] if units > kept else 0
        return (kept + min(max(0, units - kept), demand)) * price - costs
    from labor_choice import can_enter_independent_trade, occupational_tenure_multiplier
    if not can_enter_independent_trade(person, good, 0, turn)[0]:
        return None
    access = {Goods.wood: 'commons_food', Goods.wool: 'pasture', Goods.cotton: 'field'}.get(good)
    if access and effective_access(person, region, access) <= 0:
        return None
    source, inputs = recipe.get('input'), recipe.get('numInput', 0)
    stock = person.inv_get(source, 0) + sum(a.inv_get(source, 0) for a in region.agents
                                         if source is not None and a is not person and a.alive)
    if stock < inputs:
        return None
    from region_production import terrain_bonus
    units = recipe.get('production', 0) * terrain_bonus(region, good, producer=person)
    units *= occupational_tenure_multiplier(person, good, turn)
    from abundance import enabled, proficiency
    if enabled(region):
        units *= proficiency(person, good)
    from work_allocation import main_work
    work = main_work(region, person, turn, default=1)
    if enabled(region) and recipe.get('setup_good'):
        if person.inv_get(recipe['setup_good'], 0) < recipe['setup_units']:
            return None
        from economy.production_math import workshop_units
        from math import ceil
        ratio = inputs / recipe['production']
        units = workshop_units(units * work, stock, ratio, 0,
                               recipe['maxinv'] - person.inv_get(good, 0))
        materials = ceil(units * ratio)
    else:
        probability = work * max(0, 1 - person.inv_get(good, 0) / max(1, recipe.get('maxinv', 1)))
        units = int(round(units)) * probability
        materials = inputs * probability
    demand, _ = funded_sales(region, person, good, turn, price)
    return min(units, demand) * price - materials * region.recipes.get(source, {}).get('price', 0) - costs
