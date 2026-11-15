"""Numeric credit quotes may skip evidence only when policy fixes the limit."""
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from economy.credit_policy import credit_limit, assessment


class CreditLimitShortcutTests(unittest.TestCase):
    def setUp(self):
        self.bank = SimpleNamespace(capital=100, total_deposits=50,
                                    reserve_fraction=.2, total_liabilities=10,
                                    interest_rate=.1)
        self.actor = SimpleNamespace(id=7, alive=True, business_closed=False,
                                     is_government=False, is_corporation=False,
                                     credit_loss_turns=19)
        self.region = SimpleNamespace(actor_account_history=[], actor_turn_accounts=[])

    def test_temporary_loss_window_uses_live_capacity_without_forecasting(self):
        with patch('economy.credit_policy.expected_result', side_effect=AssertionError('unused forecast')):
            self.assertEqual(credit_limit(self.region, self.bank, self.actor, 19, withdrawal=20), 94)
            self.bank.total_liabilities += 20
            self.assertEqual(credit_limit(self.region, self.bank, self.actor, 19, withdrawal=20), 74)

    def test_unavailable_borrowers_cannot_use_the_grace_window(self):
        self.actor.alive = False
        self.assertEqual(credit_limit(self.region, self.bank, self.actor, 19), 0)
        self.actor.alive = True
        self.actor.business_closed = True
        self.assertEqual(credit_limit(self.region, self.bank, self.actor, 19), 0)

    def test_first_post_grace_turn_requires_profit_evidence_and_prices_interest(self):
        self.actor.credit_loss_turns = 20
        with patch('economy.credit_policy.expected_result', return_value=-1):
            self.assertEqual(credit_limit(self.region, self.bank, self.actor, 20), 0)
        with patch('economy.credit_policy.expected_result', return_value=3):
            self.assertAlmostEqual(credit_limit(self.region, self.bank, self.actor, 20), (3 - 1e-8) / .1)

    def test_recorded_profit_fixes_capacity_after_grace_without_a_new_forecast(self):
        self.actor.credit_loss_turns = 20
        self.region.actor_account_history = [dict(actor_id=7, turn=19, credit_operating_result=2)]
        with patch('economy.credit_policy.expected_result', side_effect=AssertionError('unused forecast')):
            self.assertEqual(credit_limit(self.region, self.bank, self.actor, 20), 110)

    def test_full_assessment_still_records_expected_profit_and_reason_during_grace(self):
        with patch('economy.credit_policy.expected_result', return_value=3) as forecast:
            result = assessment(self.region, self.actor, 19, new_debt=5)
        self.assertEqual(result['expected_result'], 3)
        self.assertEqual(result['reason'], 'expected_operating_profit')
        forecast.assert_called_once_with(self.region, self.actor, 19, 5, None)

    def test_government_and_frozen_bank_keep_existing_rules(self):
        self.actor.is_government = True
        self.actor.credit_loss_turns = 25
        self.assertEqual(credit_limit(self.region, self.bank, self.actor, 25), 110)
        self.bank.is_frozen = True
        self.assertEqual(credit_limit(self.region, self.bank, self.actor, 25), 0)

    def test_unrecorded_loan_still_issues_cash_and_debt_without_unused_explanation(self):
        from tests.elite_plan_fixture import firm_fixture
        region, firm, *_ = firm_fixture()
        region._run_trace = None
        before_cash, before_debt = firm.cash, region.bank.total_liabilities
        with patch('economy.credit_policy.assessment', side_effect=AssertionError('unused explanation')):
            borrowed = region.bank.Borrow(1, firm, 5, trace_region=region)
        self.assertEqual(borrowed, 5)
        self.assertEqual(firm.cash, before_cash + 5)
        self.assertEqual(region.bank.total_liabilities, before_debt + 5)


if __name__ == '__main__':
    unittest.main()
