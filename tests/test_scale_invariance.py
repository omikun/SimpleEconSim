"""Tests verifying monetary scale-invariance under 1x and 10,000x price levels."""

import sys
import os
import unittest
from types import SimpleNamespace

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
for d in ("core", "agents", "economy", "macro", "micro", "meso", "commonweal", "planning", "trace"):
    sys.path.insert(0, os.path.join(ROOT, d))

from goods import Goods
from economy.econsim_trade_money import Bank
from micro.region_market import update_price_ref


class ScaleInvarianceTests(unittest.TestCase):
    def test_price_ref_circuit_breaker_scales_with_cpi_10000x(self):
        """Prices at 10,000x CPI are not pinned at $50 and respect 100 * P_t."""
        scale = 10000.0
        bank = Bank()
        bank.base_price_index = 1.0
        bank.prev_price_index = scale  # P_t = 10,000
        region = SimpleNamespace(
            name="r0",
            bank=bank,
            agents=[],
            _price_ref={Goods.food: 15000.0},
            recipes={Goods.food: {"price": 15000.0, "maxinv": 10, "numInput": 0, "production": 1}},
            _paid_price_observations={},
            _last_turn=10,
            home_currency="USD",
        )
        update_price_ref(region, Goods.food, demand_ratio=2.0)
        new_ref = region._price_ref[Goods.food]
        self.assertGreater(new_ref, 15000.0, "Price under 10,000x CPI must not be clamped to $50")
        self.assertLessEqual(new_ref, 100.0 * scale, "Price must respect 100 * P_t circuit breaker")

    def test_bank_monetary_policy_is_scale_invariant_at_10000x(self):
        """Scaling cash, capital, loans, and prices by 10,000x yields identical rates and scaled sweeps."""
        def run_scaled(scale: float):
            gov_agent = SimpleNamespace(id=1, cash=1000.0 * scale, alive=True, is_government=True)
            gov = SimpleNamespace(agent=gov_agent)
            b = Bank(gov=gov)
            b.capital = 40000.0 * scale
            b.total_liabilities = 100000.0 * scale
            b.total_deposits = 50000.0 * scale
            b.base_price_index = 1.0 * scale
            b.prev_price_index = 2.0 * scale
            b.anti_inflation_policy_enabled = True
            b.turn_loan_interest = 500.0 * scale
            region = SimpleNamespace(
                name="r0",
                gov=gov,
                recipes={
                    Goods.food: {"price": 2.2 * scale},
                    Goods.wood: {"price": 2.2 * scale},
                    Goods.furniture: {"price": 2.2 * scale},
                },
            )
            b.PayDepositInterest([], trace_region=region)
            return b.policy_rate, b.ccyb, b.interest_rate, (gov_agent.cash - 1000.0 * scale) / scale

        r1 = run_scaled(1.0)
        r10k = run_scaled(10000.0)
        for a, b in zip(r1, r10k):
            self.assertAlmostEqual(a, b, places=6)

    def test_two_tier_central_bank_and_tile_commercial_bank_conservation(self):
        """Two-tier CB + TileBank deploys excess capital to CB reserves + depositor dividends with $0 drift."""
        from economy.central_bank import CentralBank
        class _Actor:
            def __init__(self, aid, cash, is_gov=False):
                self.id = aid; self.cash = cash; self.alive = True; self.is_government = is_gov
        gov_agent = _Actor(1, 500.0, is_gov=True)
        gov = SimpleNamespace(agent=gov_agent)
        cb = CentralBank("TestNation", "USD", gov=gov)
        cb.auto_anti_inflation_policy = True
        cb.base_price_index = 1.0
        cb.prev_price_index = 2.0

        depositor = _Actor(2, 100.0)
        b1 = Bank(gov=gov, central_bank=cb)
        b1.capital = 40000.0
        b1.total_liabilities = 50000.0
        b1.deposits[depositor] = 1000.0
        b1.total_deposits = 1000.0
        b1.turn_loan_interest = 500.0

        tile = SimpleNamespace(
            name="c0", wilderness=False, is_ocean=False, gov=gov, agents=[depositor],
            recipes={
                Goods.food: {"price": 2.2},
                Goods.wood: {"price": 2.2},
                Goods.furniture: {"price": 2.2},
            },
        )
        total_before = depositor.cash + gov_agent.cash + b1.equity
        cb.update_policy([tile], turn=1)
        self.assertTrue(cb.anti_inflation_policy_enabled)
        b1.PayDepositInterest([depositor], trace_region=tile)
        total_after = depositor.cash + gov_agent.cash + b1.equity

        self.assertAlmostEqual(total_before, total_after, places=6)
        self.assertGreater(b1.cb_reserves, 0.0, "Excess capital should park in Central Bank reserves")
        self.assertGreater(b1.total_dividends_paid, 0.0, "Excess capital should pay local depositor dividends")
        self.assertAlmostEqual(cb.total_reserves, b1.cb_reserves, places=6)

    def test_currency_redenomination_historical_names_and_exact_rescaling(self):
        """Atomic 1000:1 redenomination renames currency historically and preserves real balances + FX parity."""
        from economy.central_bank import CentralBank, next_currency_name
        self.assertEqual(next_currency_name("BRL", 0), "Cruzeiro")
        self.assertEqual(next_currency_name("BRL", 1), "Cruzado")
        self.assertEqual(next_currency_name("BRL", 2), "Cruzeiro Real")
        self.assertEqual(next_currency_name("BRL", 3), "Real")
        self.assertEqual(next_currency_name("CNY", 0), "New Yuan")
        self.assertEqual(next_currency_name("CNY", 1), "Gold Yuan")
        self.assertEqual(next_currency_name("XYZ", 0), "New XYZ")
        self.assertEqual(next_currency_name("XYZ", 1), "New XYZ 2")

        class _Actor:
            def __init__(self, aid, cash, cur):
                self.id = aid; self.cash = cash; self.remainingCash = cash
                self.wage = 1000.0; self.alive = True; self.home_currency = cur
                self.loans = []; self.wallets = {}

        gov_agent = _Actor(1, 50000.0, "CNY")
        gov = SimpleNamespace(agent=gov_agent, currency="CNY")
        cb = CentralBank("China", "CNY", gov=gov)
        cb.base_price_index = 1.0
        cb.prev_price_index = 1500.0

        dom_actor = _Actor(2, 100000.0, "CNY")
        for_actor = _Actor(3, 200.0, "USD")
        for_actor.wallets["CNY"] = 25000.0

        dom_bank = Bank(gov=gov, central_bank=cb)
        dom_bank.capital = 200000.0
        dom_bank.deposits[dom_actor] = 50000.0
        dom_bank.total_deposits = 50000.0
        dom_bank.total_liabilities = 80000.0
        dom_bank.fx_pool = 10000.0

        for_bank = Bank()
        for_bank.foreign_reserves["CNY"] = 40000.0

        desk_dom = SimpleNamespace(home="CNY", other="USD", mid=1000.0)
        desk_for = SimpleNamespace(home="USD", other="CNY", mid=0.001)

        dom_tile = SimpleNamespace(
            name="c1", home_currency="CNY", cost_of_living=5000.0, food_price=1000.0,
            all_goods_price=3000.0, recipes={Goods.food: {"price": 1000.0}},
            _price_ref={Goods.food: 1000.0}, agents=[dom_actor, gov_agent],
            bank=dom_bank, gov=gov, charity=None, forex_desks={"c2": desk_dom},
        )
        for_tile = SimpleNamespace(
            name="c2", home_currency="USD", agents=[for_actor],
            bank=for_bank, gov=None, charity=None, forex_desks={"c1": desk_for},
        )
        currencies = ["CNY", "USD"]
        total_before = (
            dom_actor.cash + gov_agent.cash + for_actor.wallets["CNY"]
            + dom_bank.equity + dom_bank.fx_pool + for_bank.foreign_reserves["CNY"]
        )
        ev = cb.redenominate([dom_tile], all_tiles=[dom_tile, for_tile],
                             currencies=currencies, factor=1000.0, turn=50)
        self.assertEqual(ev["old_currency"], "CNY")
        self.assertEqual(ev["new_currency"], "New Yuan")
        self.assertEqual(currencies, ["New Yuan", "USD"])
        self.assertEqual(dom_tile.home_currency, "New Yuan")
        self.assertAlmostEqual(dom_tile.recipes[Goods.food]["price"], 1.0, places=6)
        self.assertAlmostEqual(desk_dom.mid, 1.0, places=6)
        self.assertAlmostEqual(desk_for.mid, 1.0, places=6)
        self.assertNotIn("CNY", for_actor.wallets)
        self.assertAlmostEqual(for_actor.wallets["New Yuan"], 25.0, places=6)
        self.assertAlmostEqual(for_bank.foreign_reserves["New Yuan"], 40.0, places=6)

        total_after = (
            dom_actor.cash + gov_agent.cash + for_actor.wallets["New Yuan"]
            + dom_bank.equity + dom_bank.fx_pool + for_bank.foreign_reserves["New Yuan"]
        )
        self.assertAlmostEqual(total_after, total_before / 1000.0, places=6)


if __name__ == "__main__":
    unittest.main()
