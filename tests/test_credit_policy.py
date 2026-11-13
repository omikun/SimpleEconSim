import unittest
from types import SimpleNamespace

from economy.credit_policy import assessment, record_borrow, record_turn_result


class CreditPolicyTests(unittest.TestCase):
    def setUp(self):
        self.actor = SimpleNamespace(id=7, is_government=False,
                                     is_corporation=False,
                                     credit_unprofitable_borrow_turns=0,
                                     credit_last_unprofitable_borrow_turn=None)
        self.region = SimpleNamespace(actor_account_history=[
            {'actor_id': 7, 'turn': turn, 'credit_operating_result': -2.0}
            for turn in range(3)])

    def test_unprofitable_credit_expires_after_twenty_consecutive_turns(self):
        for turn in range(20):
            result = assessment(self.region, self.actor, turn)
            self.assertTrue(result['allowed'])
            record_borrow(self.region, self.actor, turn, result)
            record_turn_result(self.actor, -2, turn)
        self.assertEqual(20, self.actor.credit_unprofitable_borrow_turns)
        self.assertFalse(assessment(self.region, self.actor, 20)['allowed'])

    def test_multiple_loans_in_one_loss_turn_count_once(self):
        result = assessment(self.region, self.actor, 4)
        record_borrow(self.region, self.actor, 4, result)
        record_borrow(self.region, self.actor, 4, result)
        self.assertEqual(0, self.actor.credit_unprofitable_borrow_turns)
        record_turn_result(self.actor, -2, 4)
        record_turn_result(self.actor, -2, 4)
        self.assertEqual(1, self.actor.credit_loss_turns)

    def test_recent_profit_resets_temporary_loss_counter(self):
        self.actor.credit_unprofitable_borrow_turns = 12
        self.region.actor_account_history = [
            {'actor_id': 7, 'turn': turn, 'credit_operating_result': 3.0}
            for turn in range(3)]
        result = assessment(self.region, self.actor, 4)
        self.assertTrue(result['allowed'])
        self.assertTrue(result['profitable'])
        record_turn_result(self.actor, result['result'])
        self.assertEqual(0, self.actor.credit_unprofitable_borrow_turns)

    def test_loss_clock_counts_turns_without_any_borrowing(self):
        for turn in range(20):
            record_turn_result(self.actor, -1, turn)
        self.assertEqual(self.actor.credit_loss_turns, 20)
        self.assertFalse(assessment(self.region, self.actor, 7)['allowed'])

    def test_expected_profit_can_finance_recovery_after_loss_window(self):
        from tests.elite_plan_fixture import firm_fixture
        region, firm, *_ = firm_fixture()
        firm.cash = 0
        firm.credit_unprofitable_borrow_turns = 20
        result = assessment(region, firm, 1, 10)
        self.assertTrue(result['allowed'])
        self.assertEqual(result['reason'], 'expected_operating_profit')
        self.assertGreater(region.bank.Borrow(1, firm, 10, trace_region=region), 0)
        self.assertEqual(firm.credit_unprofitable_borrow_turns, 20)  # Actual profit resets it.

    def test_expected_profit_limit_includes_requested_interest(self):
        from tests.elite_plan_fixture import firm_fixture
        region, firm, *_ = firm_fixture()
        firm.credit_loss_turns = 20
        limit = region.bank.available_credit(1, firm, region)
        self.assertGreater(limit, 0)
        self.assertLess(limit, 1800)
        borrowed = region.bank.Borrow(1, firm, 1800, trace_region=region)
        self.assertAlmostEqual(borrowed, limit)

    def test_frozen_repayment_never_uses_unwithdrawn_deposits(self):
        from tests.elite_plan_fixture import firm_fixture
        from econsim_trade_money import PayLoans
        region, firm, *_ = firm_fixture()
        region.bank.Borrow(1, firm, 500, trace_region=region)
        region.bank.Deposit(firm, firm.cash, trace_region=region, t=1)
        region.bank.is_frozen = True
        before = region.bank.equity + sum(a.cash for a in region.agents)
        PayLoans(firm, region.bank, region, 2)
        self.assertEqual(firm.cash, 0)
        self.assertAlmostEqual(firm.loans[0].principle_paid, 4.5)
        self.assertAlmostEqual(before, region.bank.equity + sum(a.cash for a in region.agents))

    def test_existing_and_proposed_independent_trade_use_validated_expected_income(self):
        from tests.elite_plan_fixture import firm_fixture, set_fixture_price
        from economy.credit_policy import funding_quote
        from tests.test_elite_cash_accounting import person
        from goods import Goods
        region, _, _, supplier, _ = firm_fixture()
        actor = person(Goods.wood, 0)
        actor.founding_age_offset = 30
        actor.productivity = .8
        actor.credit_loss_turns = 20
        region.agents.append(actor)
        set_fixture_price(region, Goods.food, 1)
        actor.primary_livelihood = Goods.wood
        quote = funding_quote(region, actor, 10, 1, activity=Goods.furniture)
        self.assertTrue(quote['funded'])
        self.assertEqual(actor.output, Goods.wood)  # The quote never commits a career change.
        supplier.inv_set(Goods.wood, 0)
        self.assertFalse(funding_quote(region, actor, 10, 1, activity=Goods.furniture)['funded'])

    def test_negative_net_worth_does_not_trigger_excess_refinancing(self):
        from tests.elite_plan_fixture import firm_fixture
        from econsim_trade_money import borrow_if_needed
        region, firm, *_ = firm_fixture()
        region.bank.Borrow(0, firm, 30, trace_region=region)
        firm.cash = 3  # Enough for this installment despite negative net worth.
        before = region.bank.total_liabilities
        borrow_if_needed(1, firm, region.bank, region)
        self.assertEqual(region.bank.total_liabilities, before)
        self.assertEqual(firm.cash, 3)
        self.assertEqual(next(e for e in region.economic_events if e['kind'] == 'bank_loan')['turn'], 0)

    def test_cultivator_can_finance_an_actual_meal_gap_while_waiting_for_harvest(self):
        from tests.elite_plan_fixture import firm_fixture, set_fixture_price
        from region_market import borrow_food
        from goods import Goods
        region, _, person, *_ = firm_fixture()
        person.employer = None
        person.output = Goods.food
        set_fixture_price(region, Goods.food, 1)
        borrow_food(region, person, 1, 1)
        self.assertEqual(person.cash, 7)  # Four meals at the actual 1.75 order allowance.
        self.assertEqual(sum(l.principle for l in person.loans), 7)

    def test_quote_and_execution_include_savings_capacity_and_existing_debt(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.credit_policy import funding_quote, fund_cash
        region, firm, *_ = firm_fixture()
        region.bank.Deposit(firm, 15, trace_region=region, t=1)
        quote = funding_quote(region, firm, 30, 1)
        self.assertEqual(quote['withdrawal'], 15)
        self.assertEqual(quote['borrowing'], 10)
        self.assertTrue(fund_cash(region, firm, 30, 1, reason='test_funding'))
        self.assertEqual(firm.cash, 30)
        self.assertEqual(sum(l.principle for l in firm.loans), 10)
        self.assertTrue(funding_quote(region, firm, 35, 1)['funded'])

    def test_denied_full_funding_is_read_only_and_partial_funding_is_explicit(self):
        import pickle
        from tests.elite_plan_fixture import firm_fixture
        from economy.credit_policy import fund_cash, funding_quote
        region, firm, *_ = firm_fixture()
        region.bank.capital = 0
        region.bank.Deposit(firm, 10, trace_region=region, t=1)
        before = pickle.dumps((firm, region.bank))
        self.assertFalse(funding_quote(region, firm, 100, 1)['funded'])
        self.assertFalse(fund_cash(region, firm, 100, 1, reason='test_funding'))
        self.assertEqual(before, pickle.dumps((firm, region.bank)))
        self.assertFalse(fund_cash(region, firm, 100, 1, reason='test_partial', partial=True))
        self.assertGreater(firm.cash, 10)
        region.bank.is_frozen = True
        self.assertEqual(region.bank.available_credit(1, firm, region), 0)


if __name__ == '__main__':
    unittest.main()
