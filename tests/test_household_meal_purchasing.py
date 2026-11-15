"""Meal access regressions: actor roles, owned money, settlement and conservation."""
from dataclasses import replace
from pathlib import Path
from types import SimpleNamespace
import tempfile
import unittest
from unittest.mock import patch

from goods import Goods
from households import allocate, rebuild
from market_order_purpose import OrderPurpose
from nutrition import update_dependent_need
from demographics_consumption import consume_daily_food
from region_market import calculate_bid_limit, clear_discriminatory, food_after_payroll
import tests.test_food_access as food_fixture
from world_config import FULL_GAMEPLAY_FLAGS


class HouseholdMealPurchasingTests(unittest.TestCase):
    def setUp(self):
        self.fixture = food_fixture.FoodAccessTests(); self.fixture.setUp()
        self.region = self.fixture.region
        self.region.home_currency = 'USD'; self.region._last_turn = 100
        self.region._gameplay_flags = replace(FULL_GAMEPLAY_FLAGS, abundance=False)
        self.region.household_food_reserve_turns = 0
        self.region.recipes[Goods.food]['price'] = 1
        self.region._price_ref[Goods.food] = 1

    def person(self, cash=0, food=0, good=Goods.none):
        person = self.fixture.person(good, cash, food)
        person.home_currency = 'USD'
        return person

    def family(self, cash=16):
        parent, child = self.person(), self.person(cash=cash)
        child.parent = parent; child.is_native_child = True; child.birth_round = 90
        update_dependent_need(child, 100)
        parent.descendants = [child]
        rebuild(self.region, 100)
        return parent, child

    def seller(self, stock=40):
        return self.person(food=stock, good=Goods.food)

    def bad_trade_route(self, trader):
        trader.is_trader = True
        destination = SimpleNamespace(name='Destination', recipes={Goods.food: {'price': .5},
            Goods.wood: {'price': .5}}, gov=SimpleNamespace(get_trade_fee_multiplier=lambda **kw: 1))
        trader.destination_region = destination
        self.region.forex_desks = {destination.name: SimpleNamespace(buy_rate=lambda: 1)}

    def test_consumption_ignores_resale_and_production_caps_but_stock_orders_keep_them(self):
        actor = self.person(cash=94.08); actor.hungry_steps = 4
        self.bad_trade_route(actor)
        with patch('region_market.transport_cost_per_unit', return_value=1), patch(
                'economy.trade_costs.import_tariff_terms', return_value=(0, 0, 0)):
            quote = lambda purpose: calculate_bid_limit(self.region, actor, Goods.food, .7736, 2, 15,
                use_household_plan=False, purpose=purpose)
            self.assertEqual(quote(OrderPurpose.RESALE), 0)
            self.assertAlmostEqual(quote(OrderPurpose.CONSUMPTION), .92832)
            actor.output = Goods.prepared_food
            self.region.recipes[actor.output].update(input=Goods.food, numInput=1, production=1, price=0)
            self.assertEqual(quote(OrderPurpose.PRODUCTION), 0)
            self.assertGreater(quote(OrderPurpose.CONSUMPTION), 0)

    def test_funded_hungry_trader_buys_and_eats_despite_unprofitable_export_route(self):
        person = self.person(cash=94.08); person.hungry_steps = 4
        self.bad_trade_route(person); seller = self.seller()
        total = person.cash + seller.cash
        with patch('region_market.transport_cost_per_unit', return_value=1), patch(
                'economy.trade_costs.import_tariff_terms', return_value=(0, 0, 0)):
            self.assertGreater(food_after_payroll(self.region, 100), 0)
        consume_daily_food(person, region=self.region, turn=100)
        self.assertEqual(person.calorie_deficit_kcal, 0)
        self.assertEqual(person.inventory_export[Goods.food], 0)
        self.assertAlmostEqual(person.cash + seller.cash, total)
        self.assertEqual(food_after_payroll(self.region, 100), 0)

    def test_dependent_money_funds_family_meals_and_only_actual_cost_is_charged(self):
        parent, child = self.family(); seller = self.seller()
        before = sum(p.cash for p in self.region.agents)
        self.assertGreater(food_after_payroll(self.region, 100), 0)
        allocate(self.region, 100)
        for person in (parent, child):
            consume_daily_food(person, region=self.region, turn=100)
            self.assertEqual(person.calorie_deficit_kcal, 0)
        self.assertAlmostEqual(sum(p.cash for p in self.region.agents), before)
        self.assertAlmostEqual(parent.cash, 0)
        self.assertAlmostEqual(16 - child.cash, seller.cash)
        self.assertGreater(child.cash, 0)
        postings = self.region.economic_events
        advanced = sum(e['amount'] for e in postings if e['kind'] == 'household_food_advance')
        refunded = sum(e['amount'] for e in postings if e['kind'] == 'household_food_refund')
        self.assertAlmostEqual(advanced - refunded, seller.cash)
        self.assertTrue(all(e['detail']['order_purpose'] == 'consumption' for e in postings if e['kind'] == 'spot_sale'))

    def test_unfilled_and_partial_orders_refund_unused_child_money(self):
        for offered in (0, 2):
            with self.subTest(offered=offered):
                self.setUp(); parent, child = self.family(); seller = self.seller()
                with patch('region_market.calculate_ask', side_effect=lambda r, a, *args: offered if a is seller else 0):
                    food_after_payroll(self.region, 100)
                self.assertAlmostEqual(parent.cash, 0)
                self.assertAlmostEqual(child.cash + seller.cash, 16)
                self.assertGreaterEqual(child.cash, 0)
                if not offered:
                    self.assertEqual(child.cash, 16)
                else:
                    self.assertGreater(seller.cash, 0)
                    self.assertGreater(child.cash, 0)

    def test_bank_savings_are_available_without_new_debt_and_frozen_limits_apply(self):
        for frozen in (False, True):
            with self.subTest(frozen=frozen):
                self.setUp(); parent, child = self.family(cash=0); self.seller()
                self.region.bank.deposits[child] = self.region.bank.total_deposits = 16
                self.region.bank.is_frozen = frozen; self.region.bank.subsistence_withdrawal_cap = 2
                food_after_payroll(self.region, 100)
                cash = sum(p.cash for p in self.region.agents)
                self.assertAlmostEqual(cash + self.region.bank.total_deposits, 16)
                self.assertEqual(child.loans, [])
                if frozen:
                    self.assertGreaterEqual(self.region.bank.deposits[child], 14)
                else:
                    self.assertGreater(parent.inv_get(Goods.food), 0)

    def test_donations_do_not_fund_stock_inputs_or_cross_currencies_or_disabled_households(self):
        for blocked in ('already_fed', 'foreign_cash', 'disabled'):
            with self.subTest(blocked=blocked):
                self.setUp(); parent, child = self.family(); self.seller()
                if blocked == 'already_fed':
                    parent.inv_set(Goods.food, 20)
                elif blocked == 'foreign_cash':
                    child.home_currency = 'EUR'
                else:
                    self.region._gameplay_flags = replace(self.region._gameplay_flags, household_food=False)
                food_after_payroll(self.region, 100)
                self.assertEqual(child.cash, 16)
                self.assertFalse(any(e['kind'] == 'household_food_advance' for e in getattr(self.region, 'economic_events', ())))

    def test_exception_returns_unspent_advances(self):
        parent, child = self.family(); self.seller()
        with patch('region_market.clear_discriminatory', side_effect=RuntimeError('failed settlement')):
            with self.assertRaisesRegex(RuntimeError, 'failed settlement'):
                food_after_payroll(self.region, 100)
        self.assertEqual(child.cash, 16)
        self.assertAlmostEqual(parent.cash, 0)

    def test_guardian_receipts_reduce_dependents_actual_share_of_meal_cost(self):
        from state_handler import transfer_cash
        from economy.actor_accounts import recorded_cash_delta
        from economy.operating_accounts import operating_result
        parent, child = self.family(); seller = self.seller(); donor = self.person(cash=3)
        donor.is_government = True
        opening = {p.id: p.cash for p in self.region.agents}
        def clear_and_receive(*args, **kwargs):
            result = clear_discriminatory(*args, **kwargs)
            transfer_cash(donor, parent, 3, region=self.region, record_event_kind='gift', turn=100)
            return result
        with patch('region_market.clear_discriminatory', side_effect=clear_and_receive):
            food_after_payroll(self.region, 100)
        self.assertAlmostEqual(16 - child.cash, max(0, seller.cash - 3))
        for person in self.region.agents:
            self.assertAlmostEqual(person.cash - opening[person.id],
                                   recorded_cash_delta(self.region.economic_events, person.id))
        funding = [e for e in self.region.economic_events if e['kind'].startswith('household_food_')]
        self.assertEqual(operating_result(funding, child), 0)
        self.assertEqual(operating_result(funding, parent), 0)

    def test_closed_business_does_not_disable_its_owners_personal_meal(self):
        person = self.person(cash=10); person.business_closed = True; self.seller()
        food_after_payroll(self.region, 100)
        consume_daily_food(person, region=self.region, turn=100)
        self.assertEqual(person.calorie_deficit_kcal, 0)

    def test_funding_trace_links_the_actual_child_advance_to_the_meal_order(self):
        from run_trace import RunTrace
        parent, child = self.family(); self.seller()
        tmp = tempfile.TemporaryDirectory(); self.addCleanup(tmp.cleanup)
        trace = RunTrace(Path(tmp.name)/'meals.ctr', 'meal-funding'); self.region._run_trace = trace
        self.region._collective_trace_clock = dict(next=1, turn=100, phase='trade')
        food_after_payroll(self.region, 100)
        rows = trace.query(turn=100, limit=1000)['events']
        advance = next(r for r in rows if r['kind'] == 'household_food_advance')
        refund = next(r for r in rows if r['kind'] == 'household_food_refund')
        order = next(r for r in rows if r['kind'] == 'market_buyer_order_submitted')
        self.assertEqual(advance['inputs']['payer_id'], child.id)
        self.assertEqual(advance['inputs']['recipient_id'], parent.id)
        self.assertIn(advance['event_id'], order['cause_event_ids'])
        self.assertAlmostEqual(advance['value_after'] - refund['value_after'], 16 - child.cash)

    def test_fractional_meal_costs_preserve_cash_under_strict_mutation_guards(self):
        from state_handler import strict_mode
        parent, child = self.family(); seller = self.seller()
        self.region.recipes[Goods.food]['price'] = .7736
        self.region._price_ref[Goods.food] = .7736
        with strict_mode(allow_dead=False):
            food_after_payroll(self.region, 100)
        self.assertGreaterEqual(parent.cash, 0)
        self.assertGreaterEqual(child.cash, 0)
        self.assertAlmostEqual(parent.cash + child.cash + seller.cash, 16)

    def test_personal_orders_keep_goods_local_and_can_use_cash_reserved_for_business(self):
        person = self.person(cash=10); person.is_trader = True
        seller = self.person(good=Goods.wood); seller.inv_set(Goods.wood, 10)
        order = dict(agent=person, quantity=2, limit_price=2, purpose=OrderPurpose.CONSUMPTION)
        with patch('economy.elite_plan_orders.spendable_cash', return_value=0):
            units, paid, _ = clear_discriminatory(self.region, Goods.wood, 1, 2, 2, [],
                self.region.agents, 100, local_orders=dict(buyers=[order],
                    sellers=[dict(agent=seller, quantity=2, limit_price=1)]))
        self.assertEqual(units, 2)
        self.assertEqual(person.inv_get(Goods.wood), 2)
        self.assertEqual(person.inventory_export[Goods.wood], 0)
        self.assertEqual(order['spent_cash'], paid)


if __name__ == '__main__':
    unittest.main()
