"""Market indexes retain latest sales and refresh after money/history writers."""
import unittest
from goods import Goods
from economy.market_math import funded_sales
from read_observations import read_scope, physical_scope
from tests.elite_plan_fixture import firm_fixture


class MarketForecastObservationTests(unittest.TestCase):
    def test_latest_out_of_order_sales_and_seller_exclusion(self):
        region, firm, _, _, buyer = firm_fixture()
        region.economic_events = [
            dict(kind='spot_sale', good='wood', turn=1, payer_id=buyer.id, quantity=2),
            dict(kind='spot_sale', good='wood', turn=0, payer_id=buyer.id, quantity=99),
            dict(kind='spot_sale', good='wood', turn=1, payer_id=buyer.id, quantity=3),
            dict(kind='spot_sale', good='cloth', turn=-2, payer_id=buyer.id, quantity=4)]
        with read_scope():
            self.assertEqual(funded_sales(region, firm, Goods.wood, 2, 2, baskets={}), (5, 100))
            self.assertEqual(funded_sales(region, firm, Goods.cloth, 2, 2, baskets={}), (4, 100))
            self.assertEqual(funded_sales(region, buyer, Goods.wood, 2, 2, baskets={}), (0, 0))

    def test_next_financial_window_sees_new_cash_and_pruned_history(self):
        region, firm, _, _, buyer = firm_fixture()
        event = dict(kind='spot_sale', good='wood', turn=1, payer_id=buyer.id, quantity=5)
        region.economic_events = [event]
        with physical_scope():
            with read_scope():
                self.assertEqual(funded_sales(region, firm, Goods.wood, 2, 2, baskets={}), (5, 100))
            buyer.cash = 4
            with read_scope():
                self.assertEqual(funded_sales(region, firm, Goods.wood, 2, 2, baskets={}), (2, 4))
            region.economic_events = []
            with read_scope():
                self.assertEqual(funded_sales(region, firm, Goods.wood, 2, 2, baskets={}), (0, 0))


if __name__ == '__main__':
    unittest.main()
