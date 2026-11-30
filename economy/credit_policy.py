"""Common profitability and temporary-loss rules for automatic bank credit."""

from __future__ import annotations

from world_config import MAX_UNPROFITABLE_BORROW_TURNS, PROFITABILITY_LOOKBACK_TURNS
from read_observations import read_only


def actor_result(region, actor_id):
    """Return a recent average operating result, excluding loan proceeds.

    Corporate results use the existing production account's recorded operating
    result. For people and other non-corporate actors, earnings from wages and
    sales are compared with market purchases and recorded household costs.
    This is an intentionally modest cash-profit proxy; it is not a full accrual
    income statement.
    """
    cached = getattr(region, '_trace_credit_results', {})
    if (cached.get('history') is getattr(region, 'actor_account_history', None)
            and cached.get('accounts') is getattr(region, 'actor_turn_accounts', None)):
        return cached.get('results', {}).get(actor_id, (None, 0))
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


def index_results(region):
    """Rebuild the observational index when sealed account collections change."""
    history, accounts = region.actor_account_history, region.actor_turn_accounts
    by_actor = {}
    for row in [*history, *accounts]:
        by_actor.setdefault(row['actor_id'], {})[row['turn']] = row['credit_operating_result']
    results = {}
    for ident, turns in by_actor.items():
        values = [turns[t] for t in sorted(turns)[-PROFITABILITY_LOOKBACK_TURNS:]]
        results[ident] = (sum(values) / len(values), len(values))
    region._trace_credit_results = dict(history=history, accounts=accounts, results=results)


def expected_result(region, actor, turn, new_debt=0, activity=None):
    """Evidence-backed operating outlook, excluding loan/equity proceeds."""
    if region is None:
        return None
    if not getattr(actor, 'is_corporation', False):
        from economy.household_economics import operating_outlook as household_outlook
        try:
            result = household_outlook(actor, region, turn, activity)
        except (AttributeError, KeyError, TypeError):
            return None
        if result is None:
            return None
        interest = sum(l.getInterest() for l in getattr(actor, 'loans', ()) if not l.isPaid())
        return result - interest - max(0, new_debt) * region.bank.interest_rate
    try:
        from economy.firm_economics import operating_outlook
        outlook = operating_outlook(actor, region, turn)
    except (ValueError, AttributeError, KeyError):
        return None
    interest = sum(loan.getInterest() for loan in getattr(actor, 'loans', ()) if not loan.isPaid())
    interest += max(0, new_debt) * max(0, region.bank.interest_rate)
    from economy.firm_economics import owner_salary_due
    owner = getattr(actor, 'owner', None)
    salary = owner_salary_due(actor, actor.cash + outlook['operating_result'], outlook['payroll']) if (
        owner is not None and getattr(owner, 'alive', True)) else 0
    return outlook['operating_result'] - interest - salary


@read_only
def assessment(region, actor, turn, new_debt=0, activity=None):
    """Describe whether this actor may borrow at this turn."""
    if not getattr(actor, 'alive', True) or getattr(actor, 'business_closed', False):
        return dict(allowed=False, profitable=False, result=None, observations=0,
                    borrow_turns_used=loss_turns(actor), borrow_turns_remaining=0,
                    reason='borrower_unavailable')
    if getattr(actor, 'is_government', False):
        return {'allowed': True, 'profitable': True, 'result': None,
                'borrow_turns_used': 0,
                'borrow_turns_remaining': MAX_UNPROFITABLE_BORROW_TURNS,
                'reason': 'sovereign_fiscal_financing'}

    result, observations = actor_result(region, actor.id) if region is not None else (None, 0)
    expected = expected_result(region, actor, turn, new_debt, activity)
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
    """Under 'endogenous_capital', credit creation is bounded by Basel III
    Tier-1 capital adequacy (capital / capital_adequacy_ratio - liabilities).
    Under legacy 'fractional_reserve', withdrawals reduce deposit-backed capacity."""
    if getattr(bank, 'is_frozen', False):
        return 0.0
    if getattr(bank, 'banking_regime', 'endogenous_capital') == 'endogenous_capital':
        car = max(0.02, float(getattr(bank, 'capital_adequacy_ratio', 0.12) or 0.12)
                  + float(getattr(bank, 'ccyb', 0.0) or 0.0))
        max_loans = max(0.0, float(getattr(bank, 'capital', 0.0))) / car
        return max(0.0, max_loans - float(bank.total_liabilities))
    return max(0.0, (getattr(bank, 'capital', 0) + getattr(bank, 'total_deposits', 0) - withdrawal)
               * (1 - getattr(bank, 'reserve_fraction', 0)) - bank.total_liabilities)


def credit_limit(region, bank, actor, turn, withdrawal=0, activity=None):
    """Lender-owned limit shared by dry quotes and actual issuance."""
    capacity = lending_capacity(bank, withdrawal)
    if capacity <= 0:
        return 0
    if not getattr(actor, 'alive', True) or getattr(actor, 'business_closed', False):
        return 0
    # A numeric limit needs no outlook when existing policy already fixes it.
    # Full assessments at issuance still construct and record their evidence.
    if getattr(actor, 'is_government', False) or loss_turns(actor) < MAX_UNPROFITABLE_BORROW_TURNS:
        return capacity
    result, _ = actor_result(region, actor.id) if region is not None else (None, 0)
    if result is not None and result > 1e-9:
        return capacity
    credit = assessment(region, actor, turn, activity=activity)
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


def funding_quote(region, actor, target, turn, *, activity=None):
    """Pure quote for a target cash balance; no deposits or loans are moved."""
    bank = getattr(region, 'bank', None)
    cash = max(0, actor.cash)
    deposits = accessible_deposits(bank, actor)
    withdrawal = min(deposits, max(0, target - cash))
    shortfall = max(0, target - cash - withdrawal)
    capacity = credit_limit(region, bank, actor, turn, withdrawal, activity) if shortfall > 0 and bank else 0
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
