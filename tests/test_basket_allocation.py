"""Cached arithmetic must respect changed observations and independent orders."""
import unittest
from economy.basket_allocation import allocate_basket
from goods import Goods


class BasketAllocationTests(unittest.TestCase):
    def test_explicit_wallet_changes_refresh_baskets_without_sharing_mutable_results(self):
        from abundance import household_plan, household_plan_view
        from read_observations import physical_scope
        from tests.test_abundance import fixture, person
        region = fixture()
        actor = person(Goods.wood, cash=20, food=0)
        region.agents = [actor]
        with physical_scope():
            view = household_plan_view(region, actor, 20)
            self.assertIs(view, household_plan_view(region, actor, 20))
            with self.assertRaises(TypeError):
                view[Goods.food]['quantity'] = 999
            first = household_plan(region, actor, budget=20)
            first[Goods.food]['quantity'] = 999
            self.assertEqual(household_plan(region, actor, budget=20)[Goods.food]['quantity'], 8)
            self.assertEqual(household_plan(region, actor, budget=3)[Goods.food]['quantity'], 2)
            actor.remainingCash = 3
            self.assertEqual(household_plan(region, actor)[Goods.food]['quantity'], 2)
        actor.inv_set(Goods.food, 16)
        with physical_scope():
            self.assertNotIn(Goods.food, household_plan(region, actor, budget=20))

    def test_meals_and_inputs_share_one_budget_and_subtract_prior_orders(self):
        requests = ((Goods.food, 8, False, 'meals_and_replenishment', 1.5),
                    (Goods.food, 12, True, 'working_inputs', 1.5))
        plan = allocate_basket(30, 30, requests, ())
        self.assertEqual(plan[Goods.food]['quantity'], 12)
        self.assertEqual(plan[Goods.food]['uses'], ['meals_and_replenishment', 'working_inputs'])
        self.assertEqual(allocate_basket(3, 3, requests, ())[Goods.food]['quantity'], 2)

    def test_cached_plans_are_independent_and_changed_prices_and_stock_are_live(self):
        choices = ((Goods.wood, 8, 0, 1.5, 4.32),)
        first = allocate_basket(30, 30, (), choices)
        first[Goods.wood]['quantity'] = 999
        first[Goods.wood]['uses'].append('mutated')
        second = allocate_basket(30, 30, (), choices)
        self.assertEqual(second[Goods.wood]['quantity'], 2)
        self.assertEqual(second[Goods.wood]['uses'], ['comfort_and_variety'] * 2)
        self.assertEqual(allocate_basket(30, 30, (), ((Goods.wood, 8, 8, 1.5, 4.32),)), {})
        self.assertEqual(allocate_basket(30, 30, (), ((Goods.wood, 8, 0, 10, 4.32),)), {})

    def test_equal_scores_preserve_choice_order(self):
        choices = ((Goods.wood, 1, 0, 1, 2), (Goods.cloth, 1, 0, 1, 2))
        self.assertEqual(list(allocate_basket(1, 4, (), choices)), [Goods.wood])


if __name__ == '__main__':
    unittest.main()
