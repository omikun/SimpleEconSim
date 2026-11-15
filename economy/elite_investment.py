"""Sector selection, company expansion and incorporation."""
from goods import Goods
from run_trace import emit
from read_observations import read_only


@read_only
def scan_sectors(region, trace_enabled):
    """Compare evidenced operating margins, including wages and reachable inputs."""
    from economy.market_math import funded_sales, household_baskets
    from region_production import terrain_bonus
    from region_labor import evaluate_worker_reservation_wage, calculate_labor_market_tightness
    from career_transitions import working_adult
    turn = getattr(region, '_last_turn', 0)
    available = [a for a in region.agents if getattr(a, 'employer', None) is None
                 and hasattr(a, 'age') and working_adult(a, turn)
                 and (getattr(a, 'primary_livelihood', None) is None
                      or getattr(a, 'livelihood_viability', {}).get('seeking', False))]
    wage = evaluate_worker_reservation_wage(None, region, calculate_labor_market_tightness(region)) if available else 0
    best, margin, evaluations, exclusions = None, 0, [], []
    baskets = household_baskets(region)
    input_supplies = {None: 0}
    for good, recipe in region.recipes.items():
        if (good in (Goods.gov, Goods.none, Goods.foreign_luxuries, Goods.food)
                or recipe.get('import_only') or recipe.get('production', 0) <= 0):
            exclusions.append({'good': good.name, 'reason': 'no_supported_local_startup'})
            continue
        price = recipe['price'] * getattr(region, 'ASK_URGENCY_MIN', .7)
        demand, _ = funded_sales(region, None, good, turn, price, baskets=baskets)
        from region_market import calculate_ask
        offers = (sum(calculate_ask(region, a, good, price, a.employer is not None)
                      for a in region.agents if a.alive and (
                          a.inventory_export[good] if a.is_trader else a.inventory[good]) > 0)
                  if demand > 0 else 0)
        demand = max(0, demand - offers)
        need = recipe.get('numInput', 0)
        source = recipe.get('input')
        input_price = region.recipes.get(source, {}).get('price', 0)
        if source not in input_supplies:
            input_supplies[source] = sum(a.inv_get(source, 0) for a in region.agents if a.alive)
        supply = input_supplies[source]
        feasible = bool(available and demand > 0 and supply >= need)
        units = recipe['production'] * terrain_bonus(region, good) if feasible else 0
        value = min(units, demand) * price - need * input_price - wage
        evaluations.append({'good': good.name, 'funded_demand': demand,
                            'local_input_supply': supply, 'wage': wage,
                            'effective_margin': value if feasible else None,
                            'feasible': feasible})
        if feasible and value > margin:
            best, margin = good, value
    return best, margin, evaluations, exclusions


def expansion_funding(company, region, turn):
    """Equity may fill a profitable working-capital gap; it cannot create work."""
    if (not company or not getattr(company, 'alive', False)
            or getattr(company, 'business_closed', False) or not getattr(company, 'employees', ())
            or company not in region.agents or company.home_currency != region.home_currency):
        return 0
    from economy.credit_policy import expected_result, actor_result
    expected = expected_result(region, company, turn)
    observed, _ = actor_result(region, company.id)
    if (expected if expected is not None else observed or 0) <= 0:
        return 0
    from economy.firm_economics import cash_reserve
    recipe = region.recipes[company.output]
    needed = max(0, recipe.get('numInput', 0) * len(company.employees)
                 - company.inv_get(recipe.get('input'), 0))
    target = cash_reserve(company, region) + needed * region.recipes.get(recipe.get('input'), {}).get('price', 0)
    deposits = region.bank.deposits.get(company, 0) if not region.bank.is_frozen else 0
    return max(0, target - company.cash - deposits)


def expand_company(decision, company, investment_event_id, injection):
    agent, region, t = decision.agent, decision.region, decision.turn
    result = decision.result
    owner_cash_before = float(agent.cash)
    company_cash_before = float(company.cash)
    wage_before = float(company.wage)
    employee_cap_before = int(company.max_employees)
    from economy.company_finance import contribute_equity
    contribute_equity(region, agent, company, injection, t, kind='company_expansion',
                      decision_id=investment_event_id)
    # Wage quotes belong to the labor policy; funding cannot manufacture vacancies.
    result['action_taken'] = 'CAPITAL_EXPANSION'
    result['details'] = {
        'company_id': company.id, 'injection': injection,
        'new_wage': company.wage,
        'owner_cash_before': owner_cash_before,
        'owner_cash_after': float(agent.cash),
        'company_cash_before': company_cash_before,
        'company_cash_after': float(company.cash),
        'wage_before': wage_before,
        'wage_after': float(company.wage),
        'employee_cap_before': employee_cap_before,
        'employee_cap_after': int(company.max_employees)}
    return result


def incorporate_company(decision, best_sector, investment_event_id):
    agent, region, t = decision.agent, decision.region, decision.turn
    result = decision.result
    from economy.company_finance import found_company
    founder_cash_before = float(agent.cash)
    recipe = region.recipes[best_sector]
    from world_config import elite_planning_for
    turns = elite_planning_for(region).horizon
    food_p = float(region.recipes.get(Goods.food, {}).get('price', 1.0))
    from region_labor import evaluate_worker_reservation_wage, calculate_labor_market_tightness
    wage = evaluate_worker_reservation_wage(None, region, calculate_labor_market_tightness(region))
    inputs = recipe.get('numInput', 0) * region.recipes.get(recipe.get('input'), {}).get('price', 0)
    setup = recipe.get('setup_units', 0) * region.recipes.get(recipe.get('setup_good'), {}).get('price', 0)
    target = turns * (wage + inputs) + setup
    equity = min(max(0, agent.cash - food_p * 4), target)
    comp = found_company(region, agent, best_sector, t, equity=equity, target=target,
                         wage=wage, capacity=1,
                         decision_id=investment_event_id)
    if comp is None:
        return None
    region.agents.append(comp)
    result['action_taken'] = 'INCORPORATE_FIRM'
    result['details'] = {
        'company_id': comp.id, 'sector': best_sector.name,
        'wage': comp.wage, 'owner_cash_before': founder_cash_before,
        'owner_cash_after': float(agent.cash),
        'company_equity': float(comp.cash),
        'initial_employee_cap': int(comp.max_employees)}
    return result


def invest_capital(decision):
    agent, region, t = decision.agent, decision.region, decision.turn
    result = decision.result
    from households import human
    if not human(agent) or getattr(agent, 'is_lord', False):
        return None
    company = getattr(agent, 'company_owned', None)
    best_sector, best_profit_margin, sector_evaluations, sector_exclusions = (
        scan_sectors(region, decision.trace_enabled) if company is None else (None, 0, [], []))
    gap = expansion_funding(company, region, t)
    reserve = 4 * float(getattr(region, 'food_price', 1))
    injection = min(gap, max(0, agent.cash - reserve))
    company_can_expand = injection > 0
    can_incorporate = bool(company is None and not getattr(agent, 'employer', None) and best_sector)
    investment_action = ('CAPITAL_EXPANSION' if company_can_expand else
                         'INCORPORATE_FIRM' if can_incorporate else 'continue')
    if company_can_expand:
        investment_reason = 'profitable_working_capital_gap'
    elif can_incorporate:
        investment_reason = 'funded_demand_input_and_labor_screen_passed'
    elif company is not None:
        investment_reason = 'owned_company_not_expandable_in_this_currency_or_region'
    elif getattr(agent, 'employer', None):
        investment_reason = 'owner_is_employed'
    else:
        investment_reason = 'no_sector_with_positive_effective_margin'
    from run_trace import emit
    investment_event_id = emit(
        region, kind='elite_capital_allocation_evaluation',
        record_class='decision', phase='local',
        subject={'type': 'agent', 'id': agent.id,
                 'tile': getattr(region, 'name', 'default')},
        metric_id='ai.elite_economic_decision', unit='candidate',
        after=investment_action,
        formula_id='elite.capital_allocation_gate.v1',
        inputs={'opening_cash': float(agent.cash),
                'working_capital_gap': gap,
                'available_equity': max(0, agent.cash - reserve),
                'eligible_sector_evaluations': sector_evaluations,
                'excluded_sectors': sector_exclusions,
                'best_sector': (getattr(best_sector, 'name', str(best_sector))
                                if best_sector is not None else None),
                'best_effective_margin': best_profit_margin,
                'owner_is_lord': bool(getattr(agent, 'is_lord', False)),
                'owner_has_employer': bool(getattr(agent, 'employer', None)),
                'owned_company_id': (str(company.id) if company else None),
                'company_can_expand': company_can_expand,
                'can_incorporate': can_incorporate,
                'selected_branch': investment_action,
                'reason': investment_reason})
    if investment_event_id is not None:
        result['evaluation_event_ids'].append(investment_event_id)

    if company_can_expand:
        return expand_company(decision, company, investment_event_id, injection)
    if can_incorporate:
        return incorporate_company(decision, best_sector, investment_event_id)
    return None
