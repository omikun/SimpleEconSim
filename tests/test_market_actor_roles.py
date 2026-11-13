"""Ordinary order policy keeps private needs and public authorization separate."""
import unittest
from goods import Goods
from region_market import calculate_bid
from tests.elite_plan_fixture import firm_fixture


class MarketActorRoleTests(unittest.TestCase):
    def bid(self, region, actor, good):
        return calculate_bid(region, actor, good, region.recipes[good]['price'], 3,
                             region.recipes[actor.output], False, 2)

    def test_company_buys_working_inputs_and_equipment_but_no_household_goods(self):
        region, firm, *_ = firm_fixture()
        firm.cash = firm.remainingCash = 100
        self.assertGreater(self.bid(region, firm, Goods.wood), 0)
        self.assertEqual(self.bid(region, firm, Goods.rum), 0)
        self.assertEqual(self.bid(region, firm, Goods.cloth), 0)
        self.assertEqual(self.bid(region, firm, Goods.food), 0)
        region.recipes[firm.output].update(setup_good=Goods.iron, setup_units=1)
        self.assertEqual(self.bid(region, firm, Goods.iron), 1)

    def test_treasury_does_not_enter_household_or_speculative_input_orders(self):
        region, *_ = firm_fixture()
        government = region.gov.agent
        government.cash = government.remainingCash = 1000
        for good in (Goods.food, Goods.wood, Goods.furniture, Goods.rum):
            self.assertEqual(self.bid(region, government, good), 0)

    def test_household_can_still_buy_private_comforts(self):
        region, _, _, _, buyer = firm_fixture()
        buyer.cash = buyer.remainingCash = 100
        self.assertGreater(self.bid(region, buyer, Goods.furniture), 0)
