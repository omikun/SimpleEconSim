"""Observation lifetimes must end before any economic commitment."""
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from read_observations import observed, financial_observed, read_scope, physical_scope


class Holder:
    pass


class ReadObservationTests(unittest.TestCase):
    def test_cash_writers_share_physical_facts_but_next_assessment_reads_new_wallet(self):
        state = Holder()
        state.cash, state.food = 5, 3
        physical_calls = []

        @observed
        def food(actor):
            physical_calls.append(actor.food)
            return actor.food

        wallet = financial_observed(lambda actor: actor.cash)
        with physical_scope():
            self.assertEqual(wallet(state), 5)
            with read_scope():
                self.assertEqual(wallet(state), 5)
                self.assertEqual(food(state), 3)
            state.cash = 9
            self.assertEqual(wallet(state), 9)
            with read_scope():
                self.assertEqual(wallet(state), 9)
                self.assertEqual(food(state), 3)
        self.assertEqual(physical_calls, [3])

    def test_nested_queries_share_observations_but_later_stages_refresh(self):
        state = Holder()
        state.cash = 5
        calls = []

        @observed
        def funds(actor):
            calls.append(actor.cash)
            return actor.cash

        with read_scope():
            self.assertEqual(funds(state), 5)
            with read_scope():
                self.assertEqual(funds(state), 5)
        state.cash = 9
        self.assertEqual(funds(state), 9)
        with read_scope():
            self.assertEqual(funds(state), 9)
        self.assertEqual(calls, [5, 9, 9])

    def test_exception_cannot_leak_cached_state(self):
        state = Holder()
        state.stock = 3
        query = observed(lambda actor: actor.stock)
        with self.assertRaisesRegex(RuntimeError, 'abort'):
            with read_scope():
                self.assertEqual(query(state), 3)
                raise RuntimeError('abort')
        state.stock = 8
        self.assertEqual(query(state), 8)

    def test_forage_population_is_scanned_once_and_changes_are_live_afterward(self):
        import foraging
        people = [Holder(), Holder()]
        for person in people:
            person.alive = True
            person.calorie_need_kcal = 2000
        region = Holder()
        region.agents = people
        with patch.object(foraging, 'can_forage', side_effect=lambda p, r: p.alive) as eligible, \
                patch.object(foraging, 'capacity', return_value=4):
            with read_scope():
                for _ in range(5):
                    self.assertEqual(foraging.potential(people[0], region), 2)
                    self.assertEqual(foraging.potential(people[1], region), 2)
                self.assertEqual(eligible.call_count, 4)
            people[0].alive = False
            self.assertEqual(foraging.potential(people[0], region), 0)
            self.assertEqual(foraging.potential(people[1], region), 4)

    def test_unhashable_compatibility_objects_remain_live(self):
        state = SimpleNamespace(cash=1)
        query = observed(lambda actor: actor.cash)
        with read_scope():
            self.assertEqual(query(state), 1)
            state.cash = 2
            self.assertEqual(query(state), 2)

    def test_observations_are_runtime_services_outside_saved_economic_state(self):
        from simulation_checkpoint import capture_globals
        from simulation_semantics import canonical_state
        with read_scope():
            values, _ = capture_globals()
            self.assertFalse(any(name in ('read_observations', 'core.read_observations')
                                 for name, _, _ in values))
            canonical_state([], [])  # A context variable must never enter this graph.

    def test_debt_payment_and_farm_transfer_are_visible_to_the_next_scope(self):
        from livelihood_access import due_cash_for
        from farm_observations import operations_for
        region = Holder()
        claim = SimpleNamespace(debtor_id=7, status='active', due_turn=1,
                                origin='advance', balance=4, interest_rate=.1,
                                last_accrued_turn=1)
        farm = {'operator_id': 7}
        region.cash_obligations, region.farms = [claim], {'plot': farm}
        with read_scope():
            self.assertEqual(due_cash_for(7, region, 1), 4)
            self.assertEqual(list(operations_for(region, 7)), [farm])
        claim.balance = 1
        farm['operator_id'] = 8
        with read_scope():
            self.assertEqual(due_cash_for(7, region, 1), 1)
            self.assertEqual(list(operations_for(region, 7)), [])
            self.assertEqual(list(operations_for(region, 8)), [farm])


if __name__ == '__main__':
    unittest.main()
