"""Transport buyers and carriers share physical receipts and cash statements."""
import unittest
from goods import Goods
from economy.actor_accounts import begin_turn, seal_turn
from transport_market import settle_transport
from tests.elite_plan_fixture import firm_fixture


class TransportMarketTests(unittest.TestCase):
    def test_normal_market_transport_phase_uses_the_same_posted_sale_writer(self):
        from region_market import trade
        region, carrier, _, _, trader = firm_fixture()
        region.agents = [carrier, trader]
        carrier.output = Goods.transport
        carrier.inv_set(Goods.transport, 3)
        trader.is_trader = True
        trader.cash = 500
        trader.inventory_export[Goods.wood.value] = 3
        begin_turn(region, 1)
        trade(region, 1)
        rows = seal_turn(region, 1)
        self.assertTrue(all(row['unposted_cash_change'] == 0 for row in rows))
        sales = [e for e in region.economic_events if e['turn'] == 1
                 and e['kind'] == 'spot_sale' and e['good'] == Goods.transport.name]
        self.assertEqual(len(sales), 1)
        self.assertEqual(sales[0]['payer_id'], trader.id)
        self.assertEqual(sales[0]['recipient_id'], carrier.id)
        self.assertEqual(sales[0]['quantity'], trader.inv_get(Goods.transport))

    def test_partial_funded_transport_fill_posts_both_legs_once(self):
        region, carrier, _, _, trader = firm_fixture()
        region.agents = [carrier, trader]
        carrier.output = Goods.transport
        carrier.inv_set(Goods.transport, 3)
        trader.is_trader = True
        trader.cash = 7
        for actor in region.agents:
            actor.bid_transport = 4 if actor is trader else 0
            actor.ask_transport = 3 if actor is carrier else 0
            region.bought_log[actor.output][Goods.transport].append(0)
        opening = carrier.cash + trader.cash
        begin_turn(region, 1)
        self.assertEqual(settle_transport(region, region.agents, 3, 1), 2)
        self.assertEqual((trader.cash, trader.inv_get(Goods.transport)), (1, 2))
        self.assertEqual(carrier.inv_get(Goods.transport), 1)
        self.assertEqual(carrier.cash + trader.cash, opening)
        statements = {r['actor_id']: r for r in seal_turn(region, 1)}
        self.assertTrue(all(row['unposted_cash_change'] == 0 for row in statements.values()))
        self.assertEqual(statements[carrier.id]['sales_cash'], 6)
        self.assertEqual(statements[trader.id]['purchases_cash'], 6)
        self.assertEqual(region.bought_log[trader.output][Goods.transport][-1], 2)
        sales = [e for e in region.economic_events if e['kind'] == 'spot_sale' and e['turn'] == 1]
        self.assertEqual(len(sales), 1)
        self.assertEqual((sales[0]['payer_id'], sales[0]['recipient_id']), (trader.id, carrier.id))
