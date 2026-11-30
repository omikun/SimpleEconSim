import os
import sys
import unittest
from types import SimpleNamespace

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
for d in ("core", "agents", "economy", "macro", "micro", "meso"):
    p = os.path.join(ROOT, d)
    if p not in sys.path:
        sys.path.insert(0, p)

from economy.credit_policy import lending_capacity
from economy.econsim_trade_money import Bank
from goods import Goods


class TestEndogenousBanking(unittest.TestCase):
    def test_endogenous_capital_leverage_and_withdrawal_insensitivity(self):
        bank = Bank()
        self.assertEqual(bank.banking_regime, "endogenous_capital")
        self.assertAlmostEqual(lending_capacity(bank), 2000.0 / 0.12)
        # Depositor withdrawals do not shrink capital-adequacy lending capacity
        self.assertAlmostEqual(lending_capacity(bank, withdrawal=500.0), 2000.0 / 0.12)
        # Capital loss triggers ~8.33x credit contraction
        bank.capital -= 500.0
        self.assertAlmostEqual(lending_capacity(bank), 1500.0 / 0.12)

    def test_fractional_reserve_transition_prompt_and_switch(self):
        bank = Bank()
        bank.switch_banking_regime("fractional_reserve")
        self.assertEqual(bank.banking_regime, "fractional_reserve")
        # Legacy cap: (2000 + 0) * 0.9 = 1800
        self.assertAlmostEqual(lending_capacity(bank), 1800.0)
        bank.total_liabilities = 1800.0
        self.assertAlmostEqual(lending_capacity(bank), 0.0)
        bank.PayDepositInterest([])
        self.assertTrue(bank.endogenous_banking_recommended)
        # Player switches over to endogenous central banking
        bank.switch_banking_regime("endogenous_capital")
        self.assertFalse(bank.endogenous_banking_recommended)
        self.assertAlmostEqual(lending_capacity(bank), 2000.0 / 0.12 - 1800.0)

    def test_policy_rate_tightens_with_inflation(self):
        bank = Bank()
        bank.set_anti_inflation_policy(True)
        region = SimpleNamespace(
            name="r0",
            recipes={
                Goods.food: {"price": 2.0},
                Goods.wood: {"price": 4.0},
                Goods.furniture: {"price": 12.0},
            },
        )
        bank.PayDepositInterest([], trace_region=region)
        base_pr = bank.policy_rate
        # 20% price jump across goods
        region.recipes[Goods.food]["price"] = 2.4
        region.recipes[Goods.wood]["price"] = 4.8
        region.recipes[Goods.furniture]["price"] = 14.4
        bank.PayDepositInterest([], trace_region=region)
        self.assertGreater(bank.policy_rate, base_pr)
        self.assertGreaterEqual(bank.interest_rate, bank.policy_rate)

    def test_anti_inflation_ui_alert_in_normal_play_and_auto_in_testing(self):
        # Normal play: flags UI alert for player instead of auto-enabling
        bank = Bank()
        region = SimpleNamespace(
            name="r0",
            recipes={
                Goods.food: {"price": 2.0},
                Goods.wood: {"price": 4.0},
                Goods.furniture: {"price": 12.0},
            },
        )
        bank.PayDepositInterest([], trace_region=region)
        self.assertFalse(bank.anti_inflation_policy_recommended)
        self.assertFalse(bank.anti_inflation_policy_enabled)
        # 40% jump breaches 1.35x cumulative threshold
        region.recipes[Goods.food]["price"] = 2.8
        region.recipes[Goods.wood]["price"] = 5.6
        region.recipes[Goods.furniture]["price"] = 16.8
        bank.PayDepositInterest([], trace_region=region)
        self.assertTrue(bank.anti_inflation_policy_recommended)
        self.assertFalse(bank.anti_inflation_policy_enabled)
        self.assertAlmostEqual(bank.policy_rate, 0.005)
        self.assertAlmostEqual(bank.ccyb, 0.0)
        # Player decides to enable policy
        bank.set_anti_inflation_policy(True)
        self.assertTrue(bank.anti_inflation_policy_enabled)
        self.assertFalse(bank.anti_inflation_policy_recommended)

        # Testing mode: auto-enables on trigger
        auto_bank = Bank()
        auto_bank.auto_anti_inflation_policy = True
        region.recipes[Goods.food]["price"] = 2.0
        region.recipes[Goods.wood]["price"] = 4.0
        region.recipes[Goods.furniture]["price"] = 12.0
        auto_bank.PayDepositInterest([], trace_region=region)
        region.recipes[Goods.food]["price"] = 2.8
        region.recipes[Goods.wood]["price"] = 5.6
        region.recipes[Goods.furniture]["price"] = 16.8
        auto_bank.PayDepositInterest([], trace_region=region)
        self.assertTrue(auto_bank.anti_inflation_policy_enabled)
        self.assertFalse(auto_bank.anti_inflation_policy_recommended)
        self.assertGreater(auto_bank.policy_rate, 0.005)

    def test_clearing_cost_conserves_total_cash_and_preserves_capital_floor(self):
        treasury = SimpleNamespace(cash=100.0)
        gov = SimpleNamespace(agent=treasury)
        bank = Bank(gov=gov)
        bank.set_anti_inflation_policy(True)
        bank.total_liabilities = 10000.0
        bank.total_deposits = 1000.0
        # Uncollected interest alone must NOT drain bank.capital
        bank.loans.append(SimpleNamespace(getInterest=lambda: 50.0))
        bank.PayDepositInterest([])
        self.assertAlmostEqual(bank.capital, 2000.0, places=9)
        self.assertAlmostEqual(treasury.cash, 100.0, places=9)

        # Actually collected interest above NIM sweeps to treasury in double-entry
        # without ever pushing bank.capital below the $2,000 floor.
        bank.pay_interest(120.0)
        total_before = bank.capital + treasury.cash
        bank.PayDepositInterest([])
        total_after = bank.capital + treasury.cash
        self.assertAlmostEqual(total_before, total_after, places=9)
        self.assertGreater(treasury.cash, 100.0)
        self.assertGreaterEqual(bank.capital, 2000.0)
        self.assertAlmostEqual(bank.turn_loan_interest, 0.0)


if __name__ == "__main__":
    unittest.main()
