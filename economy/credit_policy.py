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
        from economy.firm_economics import production_parameters, market_parameters
        from economy.production_math import forecast_output
        recipe, good, output, slots, units, payroll = production_parameters(actor, region, turn)
        cost, price, supply, demand, _ = market_parameters(actor, region, turn, recipe, good, output)
    except (ValueError, AttributeError, KeyError):
        return None
    from abundance import enabled
    workshop = enabled(region) and recipe.get('setup_good')
    ratio = recipe['numInput'] / recipe['production'] if workshop else 0
    protected = recipe['setup_units'] if workshop and recipe['setup_good'] == good else 0
    made, used = forecast_output(slots, units, actor.inv_get(good, 0) + supply,
        recipe['numInput'], 1 / (1 + max(0, actor.hungry_steps) * .2), actor.inv_get(output, 0),
        recipe['maxinv'] * (slots if workshop else 1 + slots), ratio, protected)
    revenue = min(demand, made) * price
    interest = sum(loan.getInterest() for loan in getattr(actor, 'loans', ()) if not loan.isPaid())
    interest += max(0, new_debt) * max(0, region.bank.interest_rate)
    return revenue - used * cost - payroll - interest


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
    used = loss_turns(actor)
    if profitable:
        return {'allowed': True, 'profitable': True, 'result': result, 'expected_result': expected,
                'observations': observations, 'borrow_turns_used': used,
                'borrow_turns_remaining': max(0, MAX_UNPROFITABLE_BORROW_TURNS - used),
                'reason': 'expected_operating_profit' if expected is not None and expected > 1e-9 else 'recent_operating_profit'}
    allowed = used < MAX_UNPROFITABLE_BORROW_TURNS
    return {'allowed': allowed, 'profitable': False, 'result': result, 'expected_result': expected,
            'observations': observations, 'borrow_turns_used': used,
            'borrow_turns_remaining': max(0, MAX_UNPROFITABLE_BORROW_TURNS - used),
            'reason': ('temporary_loss_window' if allowed
                       else 'unprofitable_credit_window_exhausted')}


def record_borrow(region, actor, turn, result):
    """Loan issuance does not advance or reset the sealed-account loss clock."""
    actor.credit_last_unprofitable_borrow_turn = int(turn)


def loss_turns(actor):
    # Legacy saves retain their existing counter as the migration lower bound.
    return max(0, int(getattr(actor, 'credit_loss_turns',
                             getattr(actor, 'credit_unprofitable_borrow_turns', 0))))


def record_turn_result(actor, result, turn=None):
    """Count every sealed nonprofitable turn once, whether borrowing or not."""
    if result is None or (turn is not None and getattr(actor, 'credit_result_turn', None) == turn):
        return
    previous_turn = getattr(actor, 'credit_result_turn', None)
    previous = loss_turns(actor) if turn is None or previous_turn in (None, turn - 1) else 0
    actor.credit_loss_turns = 0 if float(result) > 1e-9 else previous + 1
    actor.credit_unprofitable_borrow_turns = actor.credit_loss_turns  # Compatibility trace field.
    actor.credit_result_turn = turn
    actor.credit_loss_clock_version = 2


def lending_capacity(bank, withdrawal=0):
    """A withdrawal reduces the deposits supporting lending capacity."""
    if getattr(bank, 'is_frozen', False):
        return 0.0
    return max(0.0, (getattr(bank, 'capital', 0) + getattr(bank, 'total_deposits', 0) - withdrawal)
               * (1 - getattr(bank, 'reserve_fraction', 0)) - bank.total_liabilities)


def credit_limit(region, bank, actor, turn, withdrawal=0):
    """Lender-owned limit shared by dry quotes and actual issuance."""
    capacity = lending_capacity(bank, withdrawal)
    if capacity <= 0:
        return 0
    credit = assessment(region, actor, turn)
    if not credit['allowed']:
        return 0
    if (credit['reason'] == 'expected_operating_profit'
            and loss_turns(actor) >= MAX_UNPROFITABLE_BORROW_TURNS
            and (credit['result'] is None or credit['result'] <= 1e-9)
            and bank.interest_rate > 0):
        capacity = min(capacity, max(0, credit['expected_result'] - 1e-8) / bank.interest_rate)
    return capacity


def accessible_deposits(bank, actor):
    if bank is None:
        return 0
    balance = max(0, bank.deposits.get(actor, 0))
    return min(balance, getattr(bank, 'subsistence_withdrawal_cap', 5)) if getattr(bank, 'is_frozen', False) else balance


def funding_quote(region, actor, target, turn):
    """Pure quote for a target cash balance; no deposits or loans are moved."""
    bank = getattr(region, 'bank', None)
    cash = max(0, actor.cash)
    deposits = accessible_deposits(bank, actor)
    withdrawal = min(deposits, max(0, target - cash))
    shortfall = max(0, target - cash - withdrawal)
    capacity = credit_limit(region, bank, actor, turn, withdrawal) if shortfall > 0 and bank else 0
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
