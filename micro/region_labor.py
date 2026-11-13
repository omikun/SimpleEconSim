"""
Labor market, hiring, firm incorporation, and wage adjustment for a Region.
"""
from treasury_trace import begin_public_change, finish_public_change

from agent import Agent, seed_traits
from goods import Goods
from random_cache import rand
from labor_contract import evaluate_firm_contracts, calculate_shift_multiplier
from labor_choice import evaluate_offer, attach_worker


def close_firm(region, firm, turn):
    """Close a legal entity without creating a human resident."""
    if getattr(firm, 'business_closed', False):
        return
    from region_finance import liquidate_wage_arrears
    liquidate_wage_arrears(region, turn, firm, reason='payroll_insolvency')
    recipient = firm.owner if firm.owner is not None and firm.owner.alive else region.gov.agent
    bank = region.bank
    deposit = bank.deposits.get(firm, 0)
    if deposit > 0 and not getattr(bank, 'is_frozen', False):
        bank.Withdraw(firm, deposit, trace_region=region, t=turn, reason='firm_liquidation')
    from state_handler import transfer_cash
    transfer_cash(firm, recipient, max(0, firm.cash), region=region,
                  kind='firm_liquidation', record_event_kind='liquidation_distribution', turn=turn)
    for good in region.goods:
        quantity = max(0, firm.inv_get(good, 0))
        if quantity:
            firm.inv_add(good, -quantity)
            recipient.inv_add(good, quantity)
    firm.business_closed = True
    firm.closed_turn = turn
    firm.max_employees = 0
    if firm.owner is not None and firm.owner.company_owned is firm:
        firm.owner.company_owned = None
    from run_trace import emit
    emit(region, kind='firm_closed', record_class='outcome', phase='labor',
         subject={'type': 'firm', 'id': firm.id, 'tile': region.name},
         metric_id='labor.firm_closure', unit='firm', before='active', after='closed',
         inputs={'recipient_id': recipient.id, 'reason': 'payroll_insolvency',
                 'entity_remains_corporation': True})


def cleanup_labor(region):
    """Clean up invalid employee/employer references."""
    living_set = set(region.agents)
    for a in region.agents:
        if a.employer and a.employer not in living_set:
            from labor_choice import record_labor_status
            record_labor_status(region, a, int(getattr(region, '_last_turn', 0) or 0),
                                before='employed', after='independent',
                                reason='employer_removed', employer_before=a.employer)
            a.employer = None
        if a.is_corporation:
            a.employees = [e for e in a.employees if e in living_set and e.employer == a]


def borrow_or_layoff(region, t):
    """Firms borrow to pay payroll or lay off workers if funds are insufficient."""
    for a in region.agents:
        if not a.is_corporation or getattr(a, 'business_closed', False):
            continue
        employees_before = len(a.employees)
        cash_before = float(a.cash)
        from economy.firm_economics import contractual_payroll
        from economy.credit_policy import fund_cash
        total_wage = contractual_payroll(a, t)
        payroll_required = total_wage
        liabilities_before = region.bank.total_liabilities
        if a.cash < total_wage:
            fund_cash(region, a, total_wage, t, reason='opening_payroll_funding', partial=True)
        while a.cash < total_wage and len(a.employees) > 0:
            e = a.employees.pop()
            e.employer = None
            agreement = getattr(e, 'labor_agreement', None)
            if agreement is not None:
                agreement.active = False
            from labor_choice import record_labor_status
            record_labor_status(region, e, t, before='employed',
                                after='independent', reason='payroll_layoff',
                                employer_before=a)
            total_wage = contractual_payroll(a, t)
        if len(a.employees) == 0 and a.cash <= 20.0:
            close_firm(region, a, t)
        from run_trace import emit
        emit(region, kind='corporate_payroll_funding_decision', record_class='outcome',
             subject={'type': 'tile', 'id': region.name, 'firm_id': a.id},
             metric_id='labor.payroll_funding', unit='workers',
             before=employees_before, after=len(a.employees),
             inputs={'cash_before': cash_before, 'cash_after': a.cash,
                     'wage': a.wage, 'payroll_required': payroll_required,
                     'bank_credit_received': region.bank.total_liabilities - liabilities_before,
                     'layoffs': employees_before - len(a.employees),
                     'firm_survives': bool(a.is_corporation)})


def incorporate(region, t):
    """Found new corporations by sole proprietors with sufficient wealth."""
    new_companies = []
    food_price = region.food_price
    startup_target = max(300, food_price * 20)
    for a in region.agents:
        if (a.employer or a.is_corporation or a.cash <= 400 or a.company_owned
            or getattr(a, 'military_unit_id', None)
            or getattr(a, 'is_government', False) or getattr(a, 'is_lord', False)
            or a.output == Goods.gov):
            continue
        company = Agent(t)
        company.is_corporation = True
        seed_traits(company)
        company.output = a.output
        company.owner = a
        company._bank_ref = region.bank
        company.home_currency = region.home_currency
        company.region = region.name
        a.company_owned = company
        for g in region.goods:
            company.inventory[g.value] = a.inv_get(g, 0)
            a.inv_set(g, 0)
        equity = min(a.cash * 0.3, a.cash - 60)
        shortfall = max(0, startup_target - equity)
        loaned = 0.0
        if shortfall > 0:
            loaned = region.bank.Borrow(t, company, shortfall, trace_region=region)
        _public_write = begin_public_change(None, a)
        a.cash -= equity
        finish_public_change(_public_write, 'region_labor:incorporate',
                             inputs={'source_writer': 'region_labor.py:incorporate:5092964921199ae3:1', 'semantic_operation_id': locals().get('operation_id')})
        _public_write = begin_public_change(None, company)
        company.cash = equity + loaned
        finish_public_change(_public_write, 'region_labor:incorporate',
                             inputs={'source_writer': 'region_labor.py:incorporate:ff54ee622d4579e7:1', 'semantic_operation_id': locals().get('operation_id')})
        if equity > 0:
            from economy.actor_accounts import record as record_economic_event
            record_economic_event(
                region, 'startup_equity', turn=t, payer_id=a.id,
                recipient_id=company.id, amount=equity,
                detail={'company_output': getattr(company.output, 'name', str(company.output))})
        sector_wages = [x.wage for x in region.agents if x.is_corporation and x.output == a.output and x.wage > 0]
        company.wage = max(sector_wages) * 1.05 if sector_wages else max(1.0, food_price * 1.5)
        company.max_employees = rand.randint(10, 25)
        company.machinery_level = 1
        company.broken_machinery = 0
        company.shift_hours = 8.0
        company.safety_investment = getattr(region, 'safety_mandate', 0.0)
        new_companies.append(company)
        from run_trace import emit
        emit(region, kind='corporate_incorporation', record_class='outcome',
             subject={'type': 'tile', 'id': region.name, 'firm_id': company.id},
             metric_id='labor.firm_incorporation', unit='local_currency',
             before=0.0, after=company.cash,
             inputs={'founder_id': a.id,
                     'output_good': getattr(company.output, 'name', str(company.output)),
                     'founder_equity': equity, 'bank_financing': loaned,
                     'startup_target': startup_target, 'food_price': food_price,
                     'initial_wage': company.wage, 'max_employees': company.max_employees})
    return new_companies


def calculate_labor_market_tightness(region) -> float:
    """Labor Tightness Ratio (LTR) = Aggregate Unfilled Vacancies / Active Job Seekers.

    LTR > 1.0 indicates an acute labor shortage (firms compete for workers).
    LTR < 1.0 indicates a labor surplus (workers compete for jobs).
    """
    total_vacancies = 0
    job_seeker_count = 0
    t = getattr(region, 'turn', 0)
    for a in region.agents:
        if not getattr(a, 'alive', True):
            continue
        if getattr(a, 'is_corporation', False):
            vacancies = getattr(a, 'max_employees', 10) - len(getattr(a, 'employees', ()))
            if vacancies > 0:
                total_vacancies += vacancies
        elif (getattr(a, 'employer', None) is None
              and not getattr(a, 'is_government', False)
              and not getattr(a, 'is_lord', False)
              and not getattr(a, 'is_trader', False)):
            br = getattr(a, 'birth_round', 0)
            if br == 0:
                job_seeker_count += 1
            else:
                age_fn = getattr(a, 'age', None)
                age_val = (t - br) if isinstance(br, (int, float)) and type(a).__name__ == 'Agent' else (age_fn(t) if callable(age_fn) else 25)
                if age_val > 20:
                    job_seeker_count += 1

    return total_vacancies / max(1, job_seeker_count)


def calculate_firm_wage_ceiling(firm, region) -> float:
    """Hard economic upper bound on wages: Marginal Revenue Product of Labor (MRPL).

    A firm cannot pay more than the net revenue a worker generates without running
    at an operational loss on every unit of output.
    """
    output_good = getattr(firm, 'output', None)
    if output_good is None or output_good not in region.recipes:
        return 10.0

    recipe = region.recipes[output_good]
    market_price = recipe.get('price', 1.0)

    input_good = recipe.get('input')
    input_cost = region.recipes[input_good]['price'] if (input_good and input_good in region.recipes) else 0.0

    shift_mult = calculate_shift_multiplier(getattr(firm, 'shift_hours', 8.0))
    machinery = getattr(firm, 'machinery_level', 1.0)
    base_prod = max(1.0, recipe.get('production', 1.0))
    units_per_worker = base_prod * shift_mult * machinery

    mrpl = (market_price - input_cost) * units_per_worker

    # Firms cap bids at 90% of MRPL to retain a 10% operating margin, with a minimum floor of 1.0
    return max(1.0, mrpl * 0.90)


def evaluate_worker_reservation_wage(worker, region, tightness: float) -> float:
    """Under labor scarcity, workers refuse starvation wages.

    Reservation wage is driven by subsistence food cost and market tightness.
    """
    food_price = region.recipes.get(Goods.food, {}).get('price', 1.0)
    base_subsistence = food_price * 1.25

    if tightness > 1.0:
        scarcity_premium = 1.0 + min(2.0, 0.40 * (tightness - 1.0))
        return base_subsistence * scarcity_premium
    else:
        return base_subsistence * 0.85


def _record_labor_decision(region, decision):
    """Keep the full audit trail of offers accepted or refused."""
    log = getattr(region, 'labor_decision_log', None)
    if log is None:
        region.labor_decision_log = []
        log = region.labor_decision_log
    row = {
        'turn': decision.turn,
        'worker_id': decision.worker_id,
        'firm_id': decision.firm_id,
        'accepted': decision.accepted,
        'reason': decision.reason,
        'offer': round(decision.offered_wage, 4),
        'reservation': round(decision.reservation_wage, 4),
    }
    from collective_trace_clock import stamp
    log.append(stamp(region, row))
    from run_trace import emit
    emit(region, kind='labor_offer_decision', record_class='outcome',
         subject={'type': 'tile', 'id': region.name,
                  'worker_id': decision.worker_id, 'firm_id': decision.firm_id},
         metric_id='labor.hiring_decision', unit='accepted',
         after=1 if decision.accepted else 0,
         inputs={'reason': decision.reason, 'offered_wage': decision.offered_wage,
                 'reservation_wage': decision.reservation_wage,
                 'scenario_owner_policy': bool(getattr(region, 'scenario_owner_policy', False))})


def hire_workers(region, t):
    """Compatibility entry point: hiring shares the regional career market."""
    from career_transitions import step_careers
    from world_config import gameplay_flags_for
    return step_careers(region, t, independent=gameplay_flags_for(region).career_mobility)


def adjust_wages(region, t):
    """Adjust firm wages dynamically based on labor tightness, MRPL ceiling, and cash."""
    from world_config import gameplay_flags_for
    if (not gameplay_flags_for(region).wage_quotes
            or not getattr(region, 'responsive_wages', True)):
        return
    tightness = calculate_labor_market_tightness(region)
    reservation_wage = evaluate_worker_reservation_wage(None, region, tightness)
    is_statute = getattr(region, 'statute_of_laborers', False)
    wage_cap = getattr(region, 'maximum_wage_cap', None) if is_statute else None

    for a in region.agents:
        if not getattr(a, 'is_corporation', False):
            continue

        from economy.elite_plan_orders import active_plan
        if active_plan(region, a):
            if wage_cap is not None:
                a.wage = min(a.wage, wage_cap)
            continue

        current_workers = len(getattr(a, 'employees', []))
        has_vacancies = current_workers < getattr(a, 'max_employees', 10)
        payroll = current_workers * a.wage
        mrpl_ceiling = calculate_firm_wage_ceiling(a, region)
        effective_max = min(mrpl_ceiling, wage_cap) if wage_cap is not None else mrpl_ceiling
        wage_before = float(a.wage)
        decision_reason = 'no_change'

        # 1. ACUTE LABOR SHORTAGE (Tightness > 1.0)
        if tightness > 1.0:
            needs_raise = (a.wage < reservation_wage) or has_vacancies
            # If firm has enough cash cushion to pay payroll and wage is below ceiling, bid up wages
            if needs_raise and a.cash > max(10.0, payroll * 1.1) and a.wage < effective_max:
                shortage_intensity = min(3.0, tightness - 1.0)
                bid_increment = max(0.10, a.wage * 0.10 * shortage_intensity)
                a.wage = min(effective_max, a.wage + bid_increment)
                decision_reason = 'labor_shortage_raise'
            elif needs_raise:
                decision_reason = 'shortage_raise_blocked_by_cash_or_ceiling'
            else:
                decision_reason = 'shortage_no_raise_needed'
        # 2. PROFITABLE EXPANSION in balanced market
        elif a.cash > payroll * 5 and has_vacancies:
            if a.wage < effective_max:
                a.wage = min(effective_max, a.wage * 1.02)
                decision_reason = 'profitable_vacancy_expansion'
            else:
                decision_reason = 'expansion_at_mrpl_ceiling'
        # 3. LABOR SURPLUS (Tightness < 0.8): Downward pressure only if cash constrained
        elif tightness < 0.8 and a.cash < payroll * 2.5 and current_workers > 0:
            food_price = region.recipes.get(Goods.food, {}).get('price', 1.0)
            subsistence_floor = food_price * 1.0
            a.wage = max(subsistence_floor, a.wage * 0.96)
            decision_reason = 'cash_constrained_labor_surplus_cut'

        # 4. Enforce legal maximum wage cap if statute is active
        if wage_cap is not None and a.wage > wage_cap:
            a.wage = wage_cap
            decision_reason = 'statutory_wage_cap'

        from run_trace import emit
        emit(region, kind='corporate_wage_decision', record_class='calculation',
             subject={'type': 'tile', 'id': region.name, 'firm_id': a.id},
             metric_id='labor.corporate_wage', unit='local_currency_per_turn',
             before=wage_before, after=float(a.wage),
             formula_id='labor.tightness_mrpl_cash_policy.v1',
             inputs={'decision_reason': decision_reason,
                     'labor_market_tightness': tightness,
                     'worker_count': current_workers,
                     'vacancies': max(0, a.max_employees - current_workers),
                     'cash': a.cash, 'payroll': payroll,
                     'mrpl_wage_ceiling': mrpl_ceiling,
                     'effective_wage_ceiling': effective_max,
                     'reservation_wage': reservation_wage,
                     'wage_cap': wage_cap,
                     'food_price': region.recipes.get(Goods.food, {}).get('price', 1.0)})


def run_labour(region, t, *, defer_careers=False, market_enabled=True,
               wage_quotes_enabled=True):
    """Run all labor phases and return any newly founded corporations."""
    cleanup_labor(region)
    borrow_or_layoff(region, t)
    new_companies = incorporate(region, t) if market_enabled else []
    if market_enabled and wage_quotes_enabled:
        adjust_wages(region, t)
    else:
        _record_frozen_wage_quotes(region, t)
    if not defer_careers:
        hire_workers(region, t)
    for a in region.agents:
        if getattr(a, 'is_corporation', False):
            evaluate_firm_contracts(a, region, t)
            safety_inv = getattr(a, 'safety_investment', 0.0)
            if safety_inv > 0.0 and len(a.employees) > 0 and getattr(region, 'gov', None) and getattr(region.gov, 'agent', None):
                cost = min(a.cash, len(a.employees) * safety_inv)
                if cost > 0.0:
                    _public_write = begin_public_change(None, a)
                    a.cash -= cost
                    finish_public_change(_public_write, 'region_labor:run_labour',
                                         inputs={'source_writer': 'region_labor.py:run_labour:a9b60996880db755:1', 'semantic_operation_id': locals().get('operation_id')})
                    _public_write = begin_public_change(None, region.gov.agent)
                    region.gov.agent.cash += cost
                    finish_public_change(_public_write, 'region_labor:run_labour',
                                         inputs={'source_writer': 'region_labor.py:run_labour:77a76a323b396f1b:1', 'semantic_operation_id': locals().get('operation_id')})
                    from economy.actor_accounts import record as record_economic_event
                    record_economic_event(
                        region, 'safety_investment', turn=t,
                        payer_id=a.id, recipient_id=region.gov.agent.id,
                        amount=cost,
                        detail={'workers_covered': len(a.employees),
                                'per_worker_investment': safety_inv})
    return new_companies


def _record_frozen_wage_quotes(region, turn):
    """Emit unchanged wage samples while labor market adjustment is disabled."""
    from run_trace import emit
    for firm in region.agents:
        if not getattr(firm, 'is_corporation', False):
            continue
        wage = float(getattr(firm, 'wage', 0.0))
        emit(region, kind='corporate_wage_decision', record_class='calculation',
             subject={'type': 'tile', 'id': region.name, 'firm_id': firm.id},
             metric_id='labor.corporate_wage',
             unit='local_currency_per_turn', before=wage, after=wage,
             formula_id='labor.disabled_market_frozen_wage.v1',
             inputs={'turn': int(turn), 'decision_reason': 'labor_market_disabled',
                     'wage_unchanged': True})
