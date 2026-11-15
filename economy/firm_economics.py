"""Shared physical production, funded market and contractual cash requirements.

These observations are used by banking, labor, investment and planning; none
of the functions issues a loan, posts an order or mutates production.
"""
from read_observations import financial_observed
def production_parameters(firm, region, turn, worker_limit=None):
    from goods import Goods
    from labor_contract import preview_labor_agreement, calculate_work_effort
    from region_production import terrain_bonus
    from work_allocation import main_work, available_work
    from economy.production_math import production_per_slot
    from abundance import enabled, proficiency
    from engineering import production_work_share
    recipe = region.recipes.get(getattr(firm, 'output', None), {})
    good, output = recipe.get('input'), getattr(firm, 'output', None)
    if (not getattr(firm, 'is_corporation', False) or not getattr(firm, 'alive', True)
            or getattr(firm, 'business_closed', False)
            or output in (Goods.food, Goods.prepared_food, Goods.wood, Goods.cotton, Goods.sugar, Goods.tobacco)
            or not isinstance(good, Goods) or good in (Goods.food, Goods.prepared_food)
            or recipe.get('numInput', 0) <= 0 or recipe.get('production', 0) <= 0
            or getattr(firm, 'pay_mode', 'cash') != 'cash'
            or any(c.get('lender_id') == firm.id and c.get('status') == 'active'
                   for c in getattr(region, 'offtake_contracts', ()))):
        raise ValueError('unsupported_production_or_financing')
    workers = [w for w in firm.employees if getattr(w, 'alive', True)
               and not w.is_striking and not w.in_revolt
               and w.id not in getattr(region, 'pollution_revolt_ids', ())]
    participant_ids = {firm.id, *(w.id for w in workers)}
    if not workers or any(f.get('operator_id') in participant_ids or f.get('employer_id') == firm.id
                          for f in getattr(region, 'farms', {}).values()):
        raise ValueError('unsupported_workforce_or_crop_work')
    if worker_limit is not None:
        workers = workers[:worker_limit]
    efforts = []
    for worker in workers:
        agreement = preview_labor_agreement(worker, firm, turn)
        work = main_work(region, worker, turn, default=max(0, available_work(region, worker, turn)
                                                        - production_work_share(worker, turn)))
        efforts.append(calculate_work_effort(agreement.hours, agreement.pace, 1,
                                           getattr(worker, 'work_fatigue', 0)) * work)
    machinery = max(0, getattr(firm, 'machinery_level', 1) - getattr(firm, 'broken_machinery', 0))
    practice = sum(proficiency(w, output) for w in workers) / len(workers) if enabled(region) else 1
    units = production_per_slot(recipe['production'], len(workers),
        terrain_bonus(region, output, producer=firm), sum(efforts) / len(efforts), practice, machinery)
    if enabled(region) and recipe.get('setup_good'):
        if firm.inv_get(recipe['setup_good'], 0) < recipe['setup_units']:
            raise ValueError('workshop_equipment_unavailable')
        units = recipe['production'] * sum(main_work(region, w, turn, default=1.0)
                 for w in workers) / len(workers) * practice * terrain_bonus(region, output, producer=firm)
    if units <= 0:
        raise ValueError('no_productive_work')
    payroll = sum(max(0, preview_labor_agreement(w, firm, turn).pay_rate) for w in workers)
    return recipe, good, output, len(workers), units, payroll


def market_parameters(firm, region, turn, recipe, good, output):
    from economy.market_math import ask_terms
    ref = float(region.recipes[good]['price'])
    if ref <= 0:
        raise ValueError('invalid_input_quote')
    from region_market import calculate_ask
    suppliers = [(a, calculate_ask(region, a, good, ref, a.employer is not None))
                 for a in region.agents if a is not firm and getattr(a, 'alive', True)]
    suppliers = [(a, quantity) for a, quantity in suppliers if quantity > 0]
    supply = sum(quantity for _, quantity in suppliers)
    asks = [ask_terms(ref, a.inv_get(good, 0), region.recipes[good]['maxinv'],
                     a.hungry_steps, region.ASK_URGENCY_MIN, region.ASK_URGENCY_MAX)[0]
            if a.output == good and not a.is_trader else ref for a, _ in suppliers]
    input_price = max([ref, *asks])
    output_price = float(recipe['price']) * region.ASK_URGENCY_MIN
    if output_price <= 0:
        raise ValueError('invalid_output_quote')
    from economy.market_math import funded_sales
    demand, budget = funded_sales(region, firm, output, turn, output_price)
    return input_price, output_price, supply, demand, budget


@financial_observed
def operating_outlook(firm, region, turn, *, inputs_available=None):
    """One physical/funded-demand operating estimate for all business callers."""
    from abundance import enabled
    from economy.production_math import forecast_output
    recipe, good, output, slots, units, payroll = production_parameters(firm, region, turn)
    cost, price, supply, demand, _ = market_parameters(firm, region, turn, recipe, good, output)
    workshop = enabled(region) and recipe.get('setup_good')
    ratio = recipe['numInput'] / recipe['production'] if workshop else 0
    protected = recipe['setup_units'] if workshop and recipe['setup_good'] == good else 0
    inputs = firm.inv_get(good, 0) + supply if inputs_available is None else inputs_available
    made, used = forecast_output(slots, units, inputs,
        recipe['numInput'], 1 / (1 + max(0, firm.hungry_steps) * .2), firm.inv_get(output, 0),
        recipe['maxinv'] * (slots if workshop else 1 + slots), ratio, protected)
    return dict(produced=made, inputs_used=used, funded_sales=min(demand, made),
                sales=min(demand, made) * price, input_cost=used * cost, payroll=payroll,
                required_inputs=slots * recipe['numInput'],
                operating_result=min(demand, made) * price - used * cost - payroll)


def contractual_payroll(actor, turn=None):
    from labor_contract import preview_labor_agreement
    return sum(max(0, preview_labor_agreement(w, actor, turn).pay_rate) for w in actor.employees
               if w.alive and not w.is_striking and not w.in_revolt)


def cash_reserve(actor, region):
    payroll = contractual_payroll(actor, getattr(region, '_last_turn', 0))
    claims = sum(amount for _, amount in scheduled_obligations(actor, region, getattr(region, '_last_turn', 0)))
    return payroll + max(0, float(getattr(actor, 'wage_arrears_balance', 0))) + claims


def scheduled_obligations(actor, region, turn):
    from world_config import gameplay_flags_for
    flags = gameplay_flags_for(region)
    return tuple((max(turn, o.due_turn), max(0, float(o.balance)) *
                  (1 + max(0, o.interest_rate) if o.last_accrued_turn < max(turn, o.due_turn) else 1))
                 for o in getattr(region, 'cash_obligations', ())
                 if o.debtor_id == actor.id and o.status == 'active'
                 and (o.origin != 'rent' or flags.land_rent)
                 and (o.origin != 'advance' or flags.crop_credit))




def owner_salary_due(company, cash, payroll):
    return company.wage if cash > payroll * 2 + company.wage else 0
