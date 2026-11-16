"""One phase-local snapshot; credit and physical forecasts keep their policies."""
from array import array
import math
from types import SimpleNamespace

from labor_choice import evaluate_offer as _offer
from livelihood_viability import secured_meals as _meals, assess as _assess


def number(value):
    """Keep integer conversion/products exact; unusual values use the reference."""
    return (type(value) is int and abs(value) <= 1 << 26 or
            type(value) is float and abs(value) <= 1e100 and math.isfinite(value))


def eligible(region, turn, people, firms):
    from agent import Agent
    from goods import Goods
    from region import Region
    import career_transitions as careers
    import labor_choice
    import livelihood_viability
    return (type(region) is Region and type(region.recipes) is dict
            and careers._returns is careers._REFERENCE_RETURNS
            and labor_choice.evaluate_offer is _offer
            and livelihood_viability.secured_meals is _meals
            and livelihood_viability.assess is _assess
            and getattr(_offer, '__module__', None) == 'labor_choice'
            and getattr(_meals, '__module__', None) == 'livelihood_viability'
            and all(type(p) is Agent for p in (*people, *firms))
            and all(p.primary_livelihood is None or type(p.primary_livelihood) is Goods for p in people)
            and all(careers.working_adult(p, turn) for p in people)
            and len({id(f) for f in firms}) == len(firms)
            and len({f.id for f in firms}) == len(firms))


def firm_columns(region, turn, firms):
    from goods import Goods
    from economy.credit_policy import funding_quote
    from labor_choice import _input_funding_gap
    funded = {f.id: funding_quote(region, f, (len(f.employees) + 1) * f.wage
              + _input_funding_gap(f, region), turn)['funded'] for f in firms}
    wages, reasons, meals = array('d'), bytearray(), array('d')
    for firm in firms:
        wage = max(0.0, float(firm.wage))
        reason = (1 if not firm.alive or not firm.is_corporation else
                  2 if len(firm.employees) >= int(firm.max_employees) else
                  3 if wage <= 0 or funded[firm.id] is False else 0)
        wages.append(wage)
        reasons.append(reason)
        retained = min(max(0, getattr(firm, 'contracted_food_units', 0)),
                       firm.inv_get(Goods.food, 0) / max(1, len(firm.employees)))
        if not number(retained): return None
        meals.append(retained)
    return wages, reasons, meals


def prepare(region, turn, counts, people, firms, independent):
    from goods import Goods
    from region_labor import calculate_labor_market_tightness
    from food_access import food_surplus
    from households import human
    from economy.labor_mobility import independent_recipe_gate
    goods = tuple(region.recipes)
    if any(type(g) is not Goods for g in (*goods, *(f.output for f in firms))):
        return None
    tightness = calculate_labor_market_tightness(region)
    columns = firm_columns(region, turn, firms)
    if columns is None: return None
    wages, reasons, meals = columns
    meal_cost = max(.001, 4 * region.recipes.get(Goods.food, {}).get('price', 1.0))
    market = {'offered': sum(food_surplus(a, region) for a in region.agents),
              'buyers': max(1, len(getattr(region, 'households', {})) or sum(human(a) for a in region.agents))}
    context = (max(.01, region.recipes[Goods.food]['price']),
               market['offered'] / market['buyers'], meal_cost, 1e-9, .001)
    if not all(number(v) for v in context): return None
    frame = SimpleNamespace(goods=goods, people=people, firms=firms, market=market,
        workers=[], columns=tuple(array('d') for _ in range(9)),
        identities=tuple(array('q') for _ in range(3)),
        values=array('d'), present=bytearray(), wages=wages, reasons=reasons, meals=meals,
        good_ids=array('q', (g.value for g in (*goods, *(f.output for f in firms)))),
        empty_values=array('d', [0]) * len(goods), empty_present=bytes(len(goods)),
        recipe_gates=tuple(None if good == Goods.food else independent_recipe_gate(region.recipes[good], good)
                           for good in goods),
        flags=bytearray((int(g == Goods.food) | (2 if region.recipes.get(g, {}).get('setup_good') is not None else 0))
                        for g in (*goods, *(f.output for f in firms))),
        context=array('d', context))
    indices = {id(f): i for i, f in enumerate(firms)}
    for person in people:
        row = worker_row(frame, region, turn, counts, person, tightness, indices, independent)
        if row is None:
            return None
        frame.workers.append(row)
    return frame


def worker_row(frame, region, turn, counts, person, tightness, indices, independent):
    import career_transitions as careers
    from households import demand
    from foraging import potential
    from labor_choice import reservation_inputs
    old, employer = careers.profession(person), person.employer
    current = float(employer.wage) if employer else careers._returns(region, person, old, counts, turn)[0] if old else 0.0
    write_viability = getattr(person, 'livelihood_viability', {}).get('turn') != turn
    viability = _assess(region, person, turn, current, persist=False)
    row = SimpleNamespace(person=person, old=old, employer=employer, current=current,
                          viability=viability, write_viability=write_viability,
                          explanations=[], terms=None, current_food=None, penalty=0)
    # These positions match the native column contract, not persisted actor IDs.
    identities = (old.value if old is not None else -1,
                  person.primary_livelihood.value if person.primary_livelihood is not None else -1,
                  indices.get(id(employer), -1))
    for column, value in zip(frame.identities, identities): column.append(value)
    numeric = (current, 0, 1, viability['necessities_cost'], 0, 0, 0, 0, 0)
    values, present = frame.empty_values, frame.empty_present
    if viability['seeking']:
        family = demand(person, region, reserve_turns=0)
        normal = max(.001, family['ordinary'])
        row.current_food = _meals(region, person, old, current, employer, frame.market)
        row.penalty = float(employer.wage) * 2 if employer and getattr(region, 'labor_laws', {}).get('quit_penalty') == 'enacted' else 0
        if any(firm is not employer for firm in frame.firms):
            reservation, outside_food, due_cash = reservation_inputs(person, region, turn, tightness)
            row.terms = reservation, outside_food, max(0.0, due_cash)
        numeric = (current, row.current_food, normal, viability['necessities_cost'], row.penalty,
                   family['ordinary'], family['available'] / 10 + potential(person, region), 1, 1)
    if viability['seeking'] and independent:
        values, present = [], []
        for good, gate in zip(frame.goods, frame.recipe_gates):
            include = not (good == old and employer is None)
            value, explanation = ((0.0, gate) if gate is not None else careers._returns(region, person, good, counts, turn)) if include else (0.0, None)
            values.append(value); present.append(include); row.explanations.append(explanation)
    else:
        row.explanations = (None,) * len(frame.goods)
    if not all(number(v) for v in numeric):
        return None
    if type(values) is list and not all(number(v) for v in values):
        return None
    for column, value in zip(frame.columns, numeric): column.append(value)
    frame.values.extend(values); frame.present.extend(present)
    return row
