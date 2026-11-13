import unittest
from dataclasses import FrozenInstanceError, replace
from economy.elite_planning_state import PlanningState
from economy.elite_plan_search import plan_firm
from types import SimpleNamespace


def snapshot(**changes):
    state = PlanningState(1, 'Fixture', 'local', 0, 'opening', 'wood', 'furniture',
        20, 0, 0, 4, 0, 1, 2, 1, 1, 20, 3, 15, 20, 1, 8)
    return replace(state, **changes)


class PlanningContractTests(unittest.TestCase):
    def test_ordinary_policy_is_a_fallback_not_a_new_binding_plan(self):
        state = snapshot(demand_per_turn=2, buyer_budget=100, cash=0,
                         credit_capacity=1000, credit_turns_remaining=20)
        result = plan_firm(state, SimpleNamespace(max_decisions=3, horizon=4, max_states=1))
        self.assertEqual(result.reason, 'ordinary_policy_selected')
        self.assertFalse(result.steps)

    def test_snapshot_is_immutable(self):
        with self.assertRaises(FrozenInstanceError):
            snapshot().cash = 100

    def test_bounded_search_finds_chain_and_reproduces(self):
        limits = SimpleNamespace(max_decisions=3, horizon=4, max_states=200)
        state = snapshot(demand_per_turn=1, buyer_budget=60)
        result = plan_firm(state, limits)
        self.assertEqual(result, plan_firm(state, limits))
        self.assertTrue(result.steps)
        self.assertGreaterEqual(result.steps[0].quantity, 2)
        self.assertLessEqual(result.steps[0].quantity * 3 + state.payroll, state.cash)
        self.assertLessEqual(result.expanded, 200)
        self.assertFalse(any(s.quantity for s in plan_firm(snapshot(cash=3), limits).steps))
        limited = plan_firm(state, SimpleNamespace(max_decisions=3, horizon=4, max_states=1))
        self.assertEqual(limited.status, 'budget_exhausted')
        self.assertEqual(limited.expanded, 1)

    def test_repeated_batches_and_phase_waits_are_bounded(self):
        state = snapshot(cash=20, demand=5)
        limits = SimpleNamespace(max_decisions=2, horizon=4, max_states=200)
        result = plan_firm(state, limits)
        self.assertLessEqual(sum(s.quantity > 0 for s in result.steps), 2)
        self.assertTrue(any(s.turn > state.turn for s in result.steps))

    def test_no_funded_demand_cannot_make_unprofitable_chain_useful(self):
        state = snapshot(demand=0)
        result = plan_firm(state, SimpleNamespace(max_decisions=3, horizon=4, max_states=200))
        self.assertTrue(result.steps)
        self.assertTrue(all(s.quantity == 0 and s.workers == 0 for s in result.steps))

    def test_payroll_is_saved_only_after_a_future_staff_reduction(self):
        state = snapshot()
        result = plan_firm(state, SimpleNamespace(max_decisions=3, horizon=2, max_states=200))
        self.assertEqual(result.candidate_value, 25)  # 20 - 6 inputs + 15 sale - 4 wages.
        self.assertEqual([step.workers for step in result.steps], [1, 0])
        self.assertEqual(result.baseline_value, 20)  # Unfunded ordinary policy is not an executable idle baseline.
