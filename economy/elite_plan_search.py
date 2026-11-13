"""Bounded comparison of funded input/work/wait alternatives on one horizon."""
from dataclasses import replace
from heapq import heappop, heappush
from itertools import count
from math import ceil
from economy.elite_planning_state import CandidateStep, SearchResult
from economy.elite_planning_projection import purchase, finish_turn, baseline, score_terminal


def work_states(state):
    yield state
    if state.work_options:
        for n, units, payroll in state.work_options:
            if n < state.slots:
                yield replace(state, slots=n, output_per_slot=units, payroll=payroll)
    yield replace(state, slots=0, payroll=0)


def required_inputs(state):
    if state.workshop_ratio:
        return ceil(int(state.slots * state.output_per_slot) * state.workshop_ratio) + state.protected_inputs
    return state.slots * state.input_per_slot


def decision_count(steps, opening_workers):
    total = 0
    for step in steps:
        total += step.quantity > 0 or step.workers != opening_workers
        opening_workers = step.workers
    return total


def plan_firm(snapshot, limits):
    ordinary, ordinary_steps = baseline(snapshot, limits.horizon, with_steps=True)
    base = score_terminal(ordinary) if ordinary is not None else score_terminal(snapshot)
    queue, serial, seen = [], count(), set()
    heappush(queue, ((0, 0), next(serial), snapshot, ()))
    best, expanded = None, 0
    if ordinary is not None:
        spent = sum(s.quantity * s.limit_price for s in ordinary_steps)
        best = ((-base, sum(p for p, _, _ in ordinary.loans), spent, -ordinary.slots,
                 tuple(s.quantity for s in ordinary_steps)), ordinary_steps, base)
    while queue and expanded < limits.max_states:
        _, _, state, steps = heappop(queue)
        key = (state, decision_count(steps, snapshot.slots))
        if key in seen:
            continue
        seen.add(key)
        expanded += 1
        elapsed = state.turn - snapshot.turn
        if elapsed == limits.horizon:
            value = score_terminal(state)
            spent = sum(s.quantity * s.limit_price for s in steps)
            # Equal-value alternatives can reduce committed inputs or debt.
            changed = (steps[0].workers != snapshot.slots or
                       steps[0].quantity != snapshot.baseline_quantity)
            if changed and (ordinary is None or value >= base - 1e-9):
                rank = (-value, sum(p for p, _, _ in state.loans), spent,
                        -state.slots, tuple(s.quantity for s in steps))
                if best is None or rank < best[0]:
                    best = rank, steps, value
            continue
        variants = work_states(state)
        for variant in variants:
            required = required_inputs(variant)
            missing = max(0, required - variant.inputs)
            quantities = sorted({0, ceil(missing), ceil(missing + variant.input_per_slot),
                                 max(0, variant.baseline_quantity),
                                 *(ceil(missing + n * required)
                                   for n in range(1, limits.horizon - elapsed))})
            if not variant.slots:
                quantities = [0]
            for quantity in quantities:
                if (decision_count(steps, snapshot.slots)
                        + int(quantity > 0 or variant.slots != state.slots) > limits.max_decisions):
                    continue
                after = purchase(variant, quantity)
                successor = finish_turn(after) if after is not None else None
                if successor is None:
                    continue
                path = steps + (CandidateStep(quantity, state.input_price, state.turn, variant.slots),)
                heappush(queue, ((-elapsed - 1, -score_terminal(successor)), next(serial), successor, path))
    if best:
        _, steps, value = best
        reason = ('ordinary_policy_selected' if steps == ordinary_steps else
                  'higher_terminal_value' if value > base + 1e-9 else
                  'funded_alternative' if ordinary is None else 'same_value_lower_commitment')
        if reason == 'ordinary_policy_selected':
            return SearchResult('budget_exhausted' if queue else 'no_improvement',
                                (), base, value, expanded, reason)
        return SearchResult('budget_exhausted' if queue else 'found', steps, base, value, expanded, reason)
    return SearchResult('budget_exhausted' if queue else 'no_improvement', (), base, base, expanded,
                        'state_limit' if queue else 'no_feasible_improvement')
