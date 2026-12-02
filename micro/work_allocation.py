"""One bounded work budget for main work, crops, gathering, and engineering."""
from __future__ import annotations


def available_work(region, person, turn):
    from households import human, is_family_farm_helper
    from labor_choice import career_lifecycle_age
    if (not human(person)
            or getattr(person, 'military_unit_id', None) or getattr(person, 'in_workhouse', False)):
        return 0.0
    age = career_lifecycle_age(person, turn)
    child_helper = False
    if age < 14:
        if age < 8 or not is_family_farm_helper(person, region, turn):
            return 0.0
        child_helper = True
    result = min(1, max(0, getattr(region, 'workday_cap', 8) / 8))
    result *= max(0, 1 - min(1, getattr(person, 'health_attrition', 0) * .25))
    result *= max(.5, 1 / (1 + .2 * max(0, person.hungry_steps)))
    if getattr(person, 'subsistence_arrival_turn', None) == turn:
        result = max(0, result - getattr(person, 'subsistence_travel_work', .5))
    if child_helper:
        result *= 0.5
    return result


def begin(region, turn):
    if getattr(region, 'work_allocations', {}).get('turn') == turn:
        return region.work_allocations
    from labor_choice import career_lifecycle_age
    from households import human, is_family_farm_helper
    farm_operators = {
        f['operator_id'] for f in getattr(region, 'farms', {}).values()
        if f.get('area', 0) > 0
    }
    rows = {}
    for person in region.agents:
        if (not human(person)
                or getattr(person, 'military_unit_id', None) or getattr(person, 'in_workhouse', False)):
            continue
        age = career_lifecycle_age(person, turn)
        if age < 14 and (age < 8 or not is_family_farm_helper(person, region, turn, farm_operators)):
            continue
        available = available_work(region, person, turn)
        rows[person.id] = {'available': available, 'activities': {}, 'used': 0.0}
    region.work_allocations = {'turn': turn, 'people': rows}
    return region.work_allocations


def assign(region, person, activity, requested):
    row = region.work_allocations['people'].get(person.id)
    if row is None:
        return 0.0
    supplied = min(max(0, requested), max(0, row['available'] - row['used']))
    row['activities'][activity] = row['activities'].get(activity, 0) + supplied
    row['used'] += supplied
    return supplied


def remaining(region, person):
    row = getattr(region, 'work_allocations', {}).get('people', {}).get(person.id)
    return max(0, row['available'] - row['used']) if row else 0


def main_work(region, person, turn, *, default=None):
    state = getattr(region, 'work_allocations', {})
    if state.get('turn') != turn:
        return default
    return state['people'].get(person.id, {}).get('activities', {}).get('main', 0.0)


def finish(region, turn, *, production_enabled=True):
    from career_transitions import profession
    from goods import Goods
    from agriculture import requirements
    from engineering import production_work_share
    needs = requirements(region, turn) if production_enabled else {}
    from labor_choice import career_lifecycle_age
    from households import is_family_farm_helper
    from agriculture import phase as crop_phase
    is_tend = 2 <= crop_phase(region, turn) < 6
    farm_operators = {
        f['operator_id'] for f in getattr(region, 'farms', {}).values()
        if f.get('area', 0) > 0
    }
    people = {a.id: a for a in region.agents if a.alive}
    for person in sorted(people.values(), key=lambda a: a.id):
        age = career_lifecycle_age(person, turn)
        if age >= 14 and 'engineering' not in region.work_allocations['people'].get(person.id, {}).get('activities', {}):
            assign(region, person, 'engineering', production_work_share(person, turn))
        withholding = (person.is_striking or person.in_revolt
                       or person.id in getattr(region, 'pollution_revolt_ids', ()))
        if not withholding:
            employer = getattr(person, 'employer', None)
            helper_parent_id = (
                getattr(getattr(person, 'parent', None), 'id', None)
                if is_family_farm_helper(person, region, turn, farm_operators) else None
            )
            operations = [f for f in region.farms.values() if
                         (employer is not None and f.get('employer_id') == employer.id)
                         or f['operator_id'] == person.id
                         or (helper_parent_id is not None and f['operator_id'] == helper_parent_id)]
            for farm in operations:
                prior = sum(r['activities'].get(farm['id'], 0) for r in region.work_allocations['people'].values())
                is_helper_on_farm = (helper_parent_id is not None and farm['operator_id'] == helper_parent_id)
                cap_mult = 1.5 if (is_tend and is_helper_on_farm) else 1.0
                assign(region, person, farm['id'], max(0, needs.get(farm['id'], 0) * cap_mult - prior))
    from collections import Counter
    counts = Counter(profession(p) for p in people.values())
    # Post private seasonal work orders ONLY for genuine post-family shortfalls,
    # with break-even/profitable harvest borrowing fallback when cash is short.
    if production_enabled and needs:
        if not hasattr(region, 'seasonal_work_orders'):
            region.seasonal_work_orders = []
        food_price = max(0.01, float(region.recipes.get(Goods.food, {}).get('price', getattr(region, 'food_price', 1.0) or 1.0)))
        rate = max(1.0, 4.0 * food_price)
        bank = getattr(region, 'bank', None)
        crop_yield = float(getattr(region, 'crop_yield_per_area', 120.0) or 120.0)
        soil_fert = max(0.1, float(getattr(region, 'soil_fertility', 1.0) or 1.0))
        for key, req in needs.items():
            if req <= 0:
                continue
            prior = sum(r['activities'].get(key, 0) for r in region.work_allocations['people'].values())
            shortfall = max(0.0, req - prior)
            if shortfall <= 0.001:
                continue
            farm = region.farms.get(key)
            if farm is None:
                continue
            operator = people.get(farm['operator_id'])
            company = operator if getattr(operator, 'is_corporation', False) else getattr(operator, 'company_owned', None)
            payer = company if company is not None and company.output == Goods.food and not getattr(company, 'business_closed', False) else operator
            if payer is None:
                continue
            payroll = sum(max(0, getattr(a, 'wage', 0)) for a in getattr(payer, 'employees', ()) if a.alive)
            avail_cash = max(0.0, getattr(payer, 'cash', 0.0) - payroll)
            needed_cash = shortfall * rate
            # Break-even / profitable harvest borrowing fallback when short on cash
            if avail_cash < needed_cash and bank is not None:
                from economy.credit_policy import lending_capacity
                lcap = float(lending_capacity(bank))
                if lcap > 0.0:
                    loan_rate = float(getattr(bank, 'interest_rate', getattr(bank, 'loan_rate', 0.05)) or 0.05)
                    marginal_value = shortfall * (crop_yield / 1.5) * soil_fert * food_price
                    if marginal_value >= needed_cash * (1.0 + loan_rate):
                        borrow_amt = min(needed_cash - avail_cash, lcap)
                        if borrow_amt > 0.01:
                            bank.Borrow(turn, payer, borrow_amt, trace_region=region)
                            avail_cash = max(0.0, getattr(payer, 'cash', 0.0) - payroll)
            qty = min(shortfall, avail_cash / max(0.01, rate))
            if qty > 0.001:
                region.seasonal_work_orders.append({
                    'turn': turn, 'program_id': None,
                    'farm_id': key, 'payer_id': payer.id, 'pay_rate': rate,
                    'quantity': qty, 'delivered': 0.0, 'completed': False,
                })
    # Temporary farm jobs are real funded orders, not compulsory career changes.
    orders = getattr(region, 'seasonal_work_orders', []) if production_enabled else ()
    for order in orders:
        if order.get('turn') != turn or order.get('completed'):
            continue
        farm = region.farms.get(order['farm_id'])
        payer = next((a for a in region.agents if a.id == order['payer_id']), None)
        if farm is None or payer is None:
            continue
        short = min(order['quantity'], max(0, needs.get(farm['id'], 0) - sum(
            r['activities'].get(farm['id'], 0) for r in region.work_allocations['people'].values()))
                    )
        for person in sorted(people.values(), key=lambda a: (a.employer is not None, a.id)):
            if (short <= 0 or career_lifecycle_age(person, turn) < 14
                    or person.employer is not None or person.is_striking or person.in_revolt
                    or person.id in getattr(region, 'pollution_revolt_ids', ())):
                continue
            rate = max(.01, order['pay_rate'])
            good = profession(person)
            if good is not None and good != Goods.food:
                from economy.labor_mobility import independent_return
                alternative, _ = independent_return(region, person, good, counts[good], turn)
                if alternative > rate:
                    continue
            share = assign(region, person, farm['id'], min(short, payer.cash / rate))
            if share:
                from state_handler import transfer_cash
                transfer_cash(payer, person, share * rate, region=region,
                              kind='seasonal_farm_work', record_event_kind='wage', turn=turn)
                short -= share
                order['delivered'] += share
        order['completed'] = True
    # Flexible in-kind food-wage fallback (1-4 food per work unit) for cash-poor
    # farmers who still have unmet farm work shortfalls.
    if production_enabled and needs:
        for key, req in needs.items():
            if req <= 0:
                continue
            prior = sum(r['activities'].get(key, 0) for r in region.work_allocations['people'].values())
            shortfall = max(0.0, req - prior)
            if shortfall <= 0.001:
                continue
            farm = region.farms.get(key)
            if farm is None:
                continue
            operator = people.get(farm['operator_id'])
            company = operator if getattr(operator, 'is_corporation', False) else getattr(operator, 'company_owned', None)
            payer = company if company is not None and company.output == Goods.food and not getattr(company, 'business_closed', False) else operator
            if payer is None:
                continue
            food_surplus = max(0.0, float(payer.inv_get(Goods.food, 0)) - 4.0)
            if food_surplus < 0.5:
                continue
            food_rate = max(1.0, min(4.0, food_surplus / shortfall))
            rem = min(shortfall, food_surplus / food_rate)
            for person in sorted(people.values(), key=lambda a: (a.employer is not None, a.id)):
                if (rem <= 0.001 or person.id == payer.id or career_lifecycle_age(person, turn) < 14
                        or person.employer is not None or person.is_striking or person.in_revolt
                        or person.id in getattr(region, 'pollution_revolt_ids', ())):
                    continue
                share = assign(region, person, key, rem)
                if share > 0:
                    food_pay = share * food_rate
                    payer.inventory[Goods.food.value] = max(0.0, payer.inventory[Goods.food.value] - food_pay)
                    person.inventory[Goods.food.value] += food_pay
                    rem -= share
    for person in people.values():
        if (career_lifecycle_age(person, turn) >= 14
                and profession(person) != Goods.food and not person.is_striking and not person.in_revolt
                and person.id not in getattr(region, 'pollution_revolt_ids', ())):
            assign(region, person, 'main', remaining(region, person))
    for row in region.work_allocations['people'].values():
        if row['used'] > row['available'] + 1e-9:
            raise AssertionError('Work exceeds available turn')
