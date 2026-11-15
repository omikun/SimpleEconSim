"""Prototype boundaries must refresh after mutations and restore on exceptions."""
from collections import Counter
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from benchmarks.read_scope_prototype import observations, prototype


class ReadScopePrototypeTests(unittest.TestCase):
    def test_eligibility_is_batched_and_queries_refresh_outside_the_scope(self):
        import foraging
        people = [SimpleNamespace(alive=True, calorie_need_kcal=2000) for _ in range(2)]
        region = SimpleNamespace(agents=people)
        counts = Counter()
        with patch.object(foraging, 'can_forage', side_effect=lambda p, r: p.alive) as eligible, patch.object(foraging, 'capacity', return_value=4):
            with observations(counts) as active:
                for _ in range(5):
                    self.assertEqual(foraging.potential(people[0], region), 2)
                self.assertEqual(counts['eligibility_population_scans'], 1)
                self.assertEqual(eligible.call_count, 3)
                people[0].alive = False
                active[0] = False
                self.assertEqual(foraging.potential(people[0], region), 0)
            with observations(counts):
                self.assertEqual(foraging.potential(people[1], region), 4)

    def test_surplus_cache_does_not_leak_between_observation_windows(self):
        import food_access
        actor, region = SimpleNamespace(stock=3), SimpleNamespace()
        counts = Counter()
        with patch.object(food_access, 'food_surplus', side_effect=lambda p, r, **kw: p.stock):
            with observations(counts, surplus=True):
                self.assertEqual(food_access.food_surplus(actor, region), 3)
                self.assertEqual(food_access.food_surplus(actor, region), 3)
            actor.stock = 7
            with observations(counts, surplus=True):
                self.assertEqual(food_access.food_surplus(actor, region), 7)
        self.assertEqual(counts['surplus_computations'], 2)

    def test_patched_functions_are_restored_when_migration_fails(self):
        import sim_engine, foraging, food_access
        original_potential, original_surplus = foraging.potential, food_access.food_surplus
        with patch.object(sim_engine, 'run_migrations', side_effect=RuntimeError('stop')) as migration:
            with prototype('migration'):
                with self.assertRaisesRegex(RuntimeError, 'stop'):
                    sim_engine.run_migrations(1, [])
                self.assertIs(foraging.potential, original_potential)
                self.assertIs(food_access.food_surplus, original_surplus)
            self.assertIs(sim_engine.run_migrations, migration)


if __name__ == '__main__':
    unittest.main()
