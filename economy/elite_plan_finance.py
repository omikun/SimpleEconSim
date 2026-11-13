"""Pure financing transitions using the existing bank's quoted terms."""
from dataclasses import replace
from world_config import BANK_LOAN_PAYMENTS


def fund(state, target, *, partial=False):
    withdrawal = min(state.deposits, max(0, target - state.cash))
    capacity = max(0, state.credit_capacity - withdrawal * (1 - state.reserve_fraction))
    borrowing = max(0, target - state.cash - withdrawal)
    allowed = state.credit_profitable or state.credit_turns_remaining > 0
    available = (min(capacity, state.credit_limit) if state.credit_limit is not None else capacity) if allowed else 0
    if partial:
        borrowing = min(borrowing, available)
    if borrowing > available + 1e-9:
        return None
    return replace(state, cash=state.cash + withdrawal + borrowing,
                   deposits=state.deposits - withdrawal, credit_capacity=capacity - borrowing,
                   credit_limit=max(0, state.credit_limit - borrowing) if state.credit_limit is not None else None,
                   loans=state.loans + ((borrowing, state.interest_rate, borrowing / BANK_LOAN_PAYMENTS),)
                   if borrowing else state.loans,
                   last_borrow_turn=state.turn if borrowing else state.last_borrow_turn)


def service_loans(state):
    """Opening repayment precedes input orders, as in the live market."""
    due = sum(p * r + min(p, installment) for p, r, installment in state.loans)
    state = fund(state, due, partial=True)
    cash, deposits, paid, principal_paid, interest_paid, loans = state.cash, state.deposits, 0, 0, 0, []
    for principal, rate, installment in state.loans:
        payment = min(max(0, cash + deposits - paid), principal * rate + min(principal, installment))
        repaid = max(0, payment - principal * rate)
        interest_paid += min(payment, principal * rate)
        principal_paid += repaid
        paid += payment
        if principal - repaid > 1e-9:
            loans.append((principal - repaid, rate, installment))
    withdrawal = min(deposits, max(0, paid - cash))
    capacity_gain = principal_paid + interest_paid * (1 - state.reserve_fraction)
    policy_gain = principal_paid + (interest_paid * (1 - state.reserve_fraction)
                  if state.credit_limit == state.credit_capacity else 0)
    return replace(state, cash=cash + withdrawal - paid, deposits=deposits - withdrawal,
                   loans=tuple(loans), turn_interest=interest_paid,
                   credit_capacity=max(0, state.credit_capacity
                       + capacity_gain - withdrawal * (1 - state.reserve_fraction)),
                   credit_limit=state.credit_limit + policy_gain if state.credit_limit is not None else None)
