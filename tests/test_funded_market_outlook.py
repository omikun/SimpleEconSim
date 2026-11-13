"""Demand previews use real order rules without moving household funds."""
import pickle
import unittest
from goods import Goods
from economy.market_math import funded_sales, household_baskets
from tests.test_abundance import fixture, person


class FundedMarketOutlookTests(unittest.TestCase):
    def test_unfilled_basket_establishes_demand_before_first_sale(self):
        region = fixture()
        buyer = person(cash=100)
        region.agents = [buyer]
        region.recipes[Goods.cloth]['price'] = .2
        before = pickle.dumps(region)
        quantity, budget = funded_sales(region, None, Goods.cloth, 10, .2)
        self.assertGreater(quantity, 0)
        self.assertGreaterEqual(budget, quantity * .2)
        self.assertEqual(pickle.dumps(region), before)

    def test_food_reservations_and_saturation_bound_the_same_basket(self):
        region = fixture()
        buyer = person(cash=3, food=0)
        region.agents = [buyer]
        region.recipes[Goods.cloth]['price'] = .2
        self.assertEqual(funded_sales(region, None, Goods.cloth, 10, .2), (0, 0))
        buyer.cash = 100
        buyer.inv_set(Goods.cloth, 6)
        self.assertEqual(funded_sales(region, None, Goods.cloth, 10, .2), (0, 0))

    def test_frozen_deposits_only_contribute_the_releasable_amount(self):
        from types import SimpleNamespace
        region = fixture()
        buyer = person(cash=0)
        region.agents = [buyer]
        region.recipes[Goods.cloth]['price'] = .2
        region.bank = SimpleNamespace(deposits={buyer: 100}, is_frozen=True,
                                      subsistence_withdrawal_cap=5)
        plans = household_baskets(region)
        self.assertLessEqual(sum(o['quantity'] * o['limit'] for o in plans[buyer.id].values()), 5)
        self.assertEqual(buyer.cash, 0)
        self.assertEqual(region.bank.deposits[buyer], 100)
