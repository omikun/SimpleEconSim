"""Funding commitments do not invent profit, jobs or counterpart demand."""
import unittest
from economy.company_finance import found_company
from economy.elite_investment import expansion_funding, expand_company
from economy.elite_decision import EliteDecision
from tests.elite_plan_fixture import firm_fixture


class CompanyFinanceTests(unittest.TestCase):
    def test_commercial_firm_does_not_found_a_chain_of_private_subsidiaries(self):
        from economy.elite_investment import invest_capital
        r, firm, *_ = firm_fixture()
        firm.cash = 500
        self.assertIsNone(invest_capital(EliteDecision(firm, r, 1, 1, [])))
        self.assertIsNone(firm.company_owned)
        self.assertEqual(firm.cash, 500)

    def test_new_company_uses_one_equity_and_bank_funding_writer(self):
        r, _, _, _, owner = firm_fixture()
        before = owner.cash
        company = found_company(r, owner, owner.output, 1, equity=10, target=30, wage=4, capacity=1)
        self.assertEqual(owner.cash, before - 10)
        self.assertEqual(company.cash, 30)
        self.assertEqual(sum(l.principle for l in company.loans), 20)
        self.assertIs(owner.company_owned, company)
        self.assertEqual(len([e for e in r.economic_events if e.get('kind') == 'owner_financing']), 1)

    def test_unavailable_startup_funding_does_not_take_equity(self):
        r, _, _, _, owner = firm_fixture()
        r.bank.is_frozen = True
        before = owner.cash
        self.assertIsNone(found_company(r, owner, owner.output, 1, equity=10, target=30, wage=4, capacity=1))
        self.assertEqual(owner.cash, before)
        self.assertIsNone(owner.company_owned)

    def test_working_capital_injection_does_not_change_wages_or_headcount(self):
        r, firm, _, _, owner = firm_fixture()
        firm.cash = 0
        firm.home_currency = r.home_currency
        gap = expansion_funding(firm, r, 1)
        self.assertGreater(gap, 0)
        before = (firm.wage, firm.max_employees, list(firm.employees))
        expand_company(EliteDecision(owner, r, 1, 1, []), firm, None, gap)
        self.assertEqual(before, (firm.wage, firm.max_employees, firm.employees))
        self.assertEqual(expansion_funding(firm, r, 1), 0)
        firm.employees.clear()
        self.assertEqual(expansion_funding(firm, r, 1), 0)
