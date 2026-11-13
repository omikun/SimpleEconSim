"""Pure market/production phase forecasts; forecasts never settle live assets."""
from dataclasses import replace
from economy.production_math import forecast_output
from economy.elite_plan_finance import fund, service_loans


def purchase(state, quantity, *, reserve=True, opening_serviced=False):
    if quantity < 0 or quantity != int(quantity) or state.phase != 'opening':
        return None
    if not opening_serviced:
        state = service_loans(state)
    # Old stock can sell in this auction; new production cannot.
    sold = min(state.outputs, state.demand)
    if state.buyer_budget is not None:
        sold = min(sold, max(0, state.buyer_budget) / state.output_price)
    spent = quantity * state.input_price
    buffer = state.payroll + state.liabilities if reserve else 0
    # Input orders cannot spend proceeds from a later output clearing.
    if quantity > state.supply:
        return None
    state = fund(state, spent + max(0, buffer - sold * state.output_price))
    if state is None:
        return None
    cash = state.cash + sold * state.output_price
    return replace(state, phase='inputs', cash=cash - spent, inputs=state.inputs + quantity,
                   turn_sales=sold * state.output_price,
                   outputs=state.outputs - sold, supply=state.supply - quantity,
                   demand=state.demand - sold,
                   buyer_budget=None if state.buyer_budget is None else state.buyer_budget - sold * state.output_price)


def finish_turn(state, *, allow_unfunded=False):
    due = (sum(amount for turn, amount in state.due_schedule if turn <= state.turn)
           if state.due_schedule else state.liabilities)
    if state.phase != 'inputs':
        return None
    state = fund(state, state.payroll + due, partial=allow_unfunded)
    if state is None:
        return None
    payroll_paid = min(state.cash, state.payroll)
    dues_paid = min(max(0, state.cash - payroll_paid), due)
    unpaid = state.payroll - payroll_paid + due - dues_paid
    expected, used = forecast_output(state.slots, state.output_per_slot, state.inputs,
        state.input_per_slot, state.chance, state.outputs, state.max_inventory,
        state.workshop_ratio, state.protected_inputs)
    demand = state.demand if state.demand_per_turn is None else state.demand_per_turn
    if state.buyer_budget is not None:
        demand = min(demand, max(0, state.buyer_budget) / state.output_price)
    from world_config import MAX_UNPROFITABLE_BORROW_TURNS
    profitable = state.turn_sales - used * state.input_price - state.payroll - state.turn_interest > 1e-9
    return replace(state, turn=state.turn + 1, phase='opening', inputs=state.inputs - used,
                   outputs=state.outputs + expected, cash=state.cash - payroll_paid - dues_paid,
                   liabilities=max(0, state.liabilities - dues_paid) + state.payroll - payroll_paid,
                   due_schedule=tuple((t, amount) for t, amount in state.due_schedule if t > state.turn)
                                + (((state.turn + 1, unpaid),) if unpaid else ()),
                   demand=demand, turn_sales=0, turn_interest=0,
                   credit_turns_remaining=MAX_UNPROFITABLE_BORROW_TURNS if profitable
                   else max(0, state.credit_turns_remaining - 1))


def score_terminal(state):
    # Unsold output is valued only to the extent funded observed demand remains.
    return (state.cash + state.deposits + state.inputs * state.input_price
            + min(state.outputs, state.demand) * state.output_price - state.liabilities
            - sum(principal for principal, _, _ in state.loans))


def baseline(state, turns, *, with_steps=False):
    from economy.elite_planning_state import CandidateStep
    steps = []
    for _ in range(turns):
        state = service_loans(state)
        # Ordinary input credit covers one recipe batch, not its full buffer.
        funded = fund(state, state.input_per_slot * state.input_price)
        state = funded if funded is not None else state
        available = state.cash + state.deposits
        quantity = int(min(state.supply, max(0, available) // state.input_price,
                           max(0, state.input_per_slot * 2 * (1 + state.slots) - state.inputs)))
        steps.append(CandidateStep(quantity, state.input_price, state.turn, state.slots))
        state = purchase(state, quantity, reserve=False, opening_serviced=True)
        state = finish_turn(state, allow_unfunded=True) if state is not None else None
        if state is None:
            return (None, ()) if with_steps else None
    return (state, tuple(steps)) if with_steps else state
