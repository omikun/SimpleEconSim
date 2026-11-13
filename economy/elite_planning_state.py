"""Immutable, local-currency firm planning contracts; no live actor references."""
from dataclasses import dataclass
from economy.firm_economics import production_parameters as _production_parameters, market_parameters as _market_parameters


@dataclass(frozen=True)
class PlanningState:
    firm_id: int
    region: str
    currency: str
    turn: int
    phase: str
    input_good: str
    output_good: str
    cash: float
    inputs: float
    outputs: float
    payroll: float
    liabilities: float
    slots: int
    input_per_slot: float
    output_per_slot: float
    chance: float
    max_inventory: float
    input_price: float
    output_price: float
    supply: float
    demand: float
    baseline_quantity: int
    signature: tuple = ()
    due_schedule: tuple = ()
    demand_per_turn: float | None = None
    buyer_budget: float | None = None
    deposits: float = 0
    credit_capacity: float = 0
    reserve_fraction: float = 0
    interest_rate: float = 0
    loans: tuple = ()  # (remaining principal, rate, installment principal)
    credit_turns_remaining: int = 0
    credit_profitable: bool = False
    last_borrow_turn: int = -1
    work_options: tuple = ()
    workshop_ratio: float = 0
    protected_inputs: float = 0
    turn_sales: float = 0
    turn_interest: float = 0
    credit_limit: float | None = None


@dataclass(frozen=True)
class PlanningGoal:
    kind: str
    minimum: float
    deadline: int
    deadline_phase: str = 'inputs'

    def satisfied(self, state):
        value = state.inputs if self.kind == 'input_stock' else state.cash
        on_time = (state.turn <= self.deadline if self.kind == 'input_stock'
                   else state.turn == self.deadline)
        return (on_time and state.phase == self.deadline_phase and value >= self.minimum
                and state.cash >= state.payroll + state.liabilities)


@dataclass(frozen=True)
class CandidateStep:
    quantity: int
    limit_price: float
    turn: int
    workers: int | None = None


@dataclass(frozen=True)
class SearchResult:
    status: str
    steps: tuple
    baseline_value: float
    candidate_value: float
    expanded: int
    reason: str


def derive_goal(state):
    return PlanningGoal('input_stock', state.input_per_slot * state.slots, state.turn)


def capture_planning_state(firm, region, turn, settings=None):
    """Read supported firms only; historical fills are estimates, never assets."""
    recipe, good, output, slots, units, payroll = _production_parameters(firm, region, turn)
    input_price, output_price, supply, demand, buyer_budget = _market_parameters(firm, region, turn, recipe, good, output)
    from economy.elite_plan_orders import current_signature, cash_reserve, scheduled_obligations
    liabilities = max(0, cash_reserve(firm, region) - payroll)
    due_schedule = scheduled_obligations(firm, region, turn)
    arrears = max(0, float(getattr(firm, 'wage_arrears_balance', 0)))
    if arrears:
        due_schedule += ((turn, arrears),)
    signature = current_signature(firm, region)
    from economy.credit_policy import assessment, credit_limit, lending_capacity, accessible_deposits
    credit = assessment(region, firm, turn)
    bank = region.bank
    loans = tuple((max(0, loan.principle - loan.principle_paid), loan.interest_rate,
                   loan.principle / loan.num_payments) for loan in firm.loans if not loan.isPaid())
    from abundance import enabled
    workshop_ratio = recipe['numInput'] / recipe['production'] if enabled(region) and recipe.get('setup_good') else 0
    work_options = tuple((n, values[4], values[5]) for n in range(1, slots + 1)
                         for values in [_production_parameters(firm, region, turn, n)])
    return PlanningState(firm.id, region.name, region.home_currency, turn, 'opening',
        good.name, output.name, float(firm.cash), firm.inv_get(good, 0), firm.inv_get(output, 0),
        payroll, liabilities, slots, recipe['numInput'],
        units, 1 / (1 + max(0, firm.hungry_steps) * .2),
        recipe['maxinv'] * (1 + len(firm.employees)), input_price, output_price, supply, demand,
        int(max(0, recipe['numInput'] * 2 * (1 + len(firm.employees)) - firm.inv_get(good, 0))),
        signature, due_schedule, demand, buyer_budget,
        accessible_deposits(bank, firm),
        lending_capacity(bank), bank.reserve_fraction, bank.interest_rate, loans,
        credit['borrow_turns_remaining'], credit['profitable'],
        getattr(firm, 'credit_last_unprofitable_borrow_turn', -1) or -1,
        work_options, workshop_ratio,
        recipe['setup_units'] if workshop_ratio and recipe['setup_good'] == good else 0,
        credit_limit=credit_limit(region, bank, firm, turn))
