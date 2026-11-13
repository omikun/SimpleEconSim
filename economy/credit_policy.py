"""Common profitability and temporary-loss rules for automatic bank credit."""

from __future__ import annotations

from world_config import MAX_UNPROFITABLE_BORROW_TURNS, PROFITABILITY_LOOKBACK_TURNS


def actor_result(region, actor_id):
    """Return a recent average operating result, excluding loan proceeds.

    Corporate results use the existing production account's recorded operating
    result. For people and other non-corporate actors, earnings from wages and
    sales are compared with market purchases and recorded household costs.
    This is an intentionally modest cash-profit proxy; it is not a full accrual
    income statement.
    """
    history = list(getattr(region, 'actor_account_history', ()))
    history.extend(getattr(region, 'actor_turn_accounts', ()))
    by_turn = {}
    for row in history:
        if int(row.get('actor_id', -1)) != int(actor_id):
            continue
        turn = int(row.get('turn', -1))
        if turn >= 0:
            by_turn[turn] = row
    recent = [by_turn[turn] for turn in sorted(by_turn)[-PROFITABILITY_LOOKBACK_TURNS:]]
    if not recent:
        return None, 0
    values = [float(row.get('credit_operating_result', 0.0)) for row in recent]
    return sum(values) / len(values), len(recent)


def expected_result(region, actor, turn, new_debt=0):
    """Evidence-backed operating outlook, excluding loan/equity proceeds."""
    if region is None or not getattr(actor, 'is_corporation', False):
        return None
    try:
        from economy.elite_planning_state import _production_parameters, _market_parameters
        from economy.production_math import output_units
        recipe, good, output, slots, units, payroll = _production_parameters(actor, region, turn)
        cost, price, supply, demand, _ = _market_parameters(actor, region, turn, recipe, good, output)
    except (ValueError, AttributeError, KeyError):
        return None
    batches = min(slots, (actor.inv_get(good, 0) + supply) // recipe['numInput'])
    revenue = min(demand, output_units(batches, units)) * price
    interest = sum(loan.getInterest() for loan in getattr(actor, 'loans', ()) if not loan.isPaid())
    interest += max(0, new_debt) * max(0, region.bank.interest_rate)
    return revenue - batches * recipe['numInput'] * cost - payroll - interest


def assessment(region, actor, turn, new_debt=0):
    """Describe whether this actor may borrow at this turn."""
    if getattr(actor, 'is_government', False):
        return {'allowed': True, 'profitable': True, 'result': None,
                'borrow_turns_used': 0,
                'borrow_turns_remaining': MAX_UNPROFITABLE_BORROW_TURNS,
                'reason': 'sovereign_fiscal_financing'}

    result, observations = actor_result(region, actor.id) if region is not None else (None, 0)
    expected = expected_result(region, actor, turn, new_debt)
    profitable = (expected is not None and expected > 1e-9) or (result is not None and result > 1e-9)
    used = max(0, int(getattr(actor, 'credit_unprofitable_borrow_turns', 0)))
    same_turn = getattr(actor, 'credit_last_unprofitable_borrow_turn', None) == int(turn)
    if profitable:
        return {'allowed': True, 'profitable': True, 'result': result, 'expected_result': expected,
                'observations': observations, 'borrow_turns_used': 0,
                'borrow_turns_remaining': MAX_UNPROFITABLE_BORROW_TURNS,
                'reason': 'expected_operating_profit' if expected is not None and expected > 1e-9 else 'recent_operating_profit'}
    allowed = same_turn or used < MAX_UNPROFITABLE_BORROW_TURNS
    return {'allowed': allowed, 'profitable': False, 'result': result, 'expected_result': expected,
            'observations': observations, 'borrow_turns_used': used,
            'borrow_turns_remaining': max(0, MAX_UNPROFITABLE_BORROW_TURNS - used),
            'reason': ('temporary_loss_window' if allowed
                       else 'unprofitable_credit_window_exhausted')}


def record_borrow(region, actor, turn, result):
    """Count at most one loss-financed borrowing turn per actor per turn."""
    if result.get('profitable', False) or getattr(actor, 'is_government', False):
        if result.get('result') is not None and result['result'] > 1e-9:
            actor.credit_unprofitable_borrow_turns = 0
        return
    turn = int(turn)
    if getattr(actor, 'credit_last_unprofitable_borrow_turn', None) == turn:
        return
    actor.credit_unprofitable_borrow_turns = (
        max(0, int(getattr(actor, 'credit_unprofitable_borrow_turns', 0))) + 1)
    actor.credit_last_unprofitable_borrow_turn = turn


def record_turn_result(actor, result):
    """Reset the temporary-loss counter once the actor becomes profitable."""
    if result is not None and float(result) > 1e-9:
        actor.credit_unprofitable_borrow_turns = 0


def lending_capacity(bank, withdrawal=0):
    """A withdrawal reduces the deposits supporting lending capacity."""
    if getattr(bank, 'is_frozen', False):
        return 0.0
    return max(0.0, (bank.capital + bank.total_deposits - withdrawal)
               * (1 - bank.reserve_fraction) - bank.total_liabilities)


def funding_quote(region, actor, target, turn):
    """Pure quote for a target cash balance; no deposits or loans are moved."""
    bank = getattr(region, 'bank', None)
    cash = max(0, actor.cash)
    deposits = max(0, bank.deposits.get(actor, 0)) if bank and not bank.is_frozen else 0
    withdrawal = min(deposits, max(0, target - cash))
    shortfall = max(0, target - cash - withdrawal)
    allowed = bool(bank and assessment(region, actor, turn, shortfall)['allowed'])
    capacity = lending_capacity(bank, withdrawal) if allowed else 0
    return dict(withdrawal=withdrawal, borrowing=min(shortfall, capacity),
                capacity=capacity, required=shortfall,
                available=cash + deposits + capacity,
                funded=shortfall <= capacity + 1e-9)


def fund_cash(region, actor, target, turn, *, reason, partial=False):
    """Execute one live funding quote through the existing bank writers."""
    quote = funding_quote(region, actor, target, turn)
    if not quote['funded'] and not partial:
        return False
    if quote['withdrawal']:
        region.bank.Withdraw(actor, quote['withdrawal'], trace_region=region, t=turn, reason=reason)
    shortfall = max(0, target - actor.cash)
    if shortfall and quote['borrowing']:
        region.bank.Borrow(turn, actor, min(shortfall, quote['borrowing']), trace_region=region)
    return actor.cash + 1e-9 >= target
