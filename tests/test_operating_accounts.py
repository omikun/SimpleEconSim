import unittest
from types import SimpleNamespace
from economy.operating_accounts import operating_result


class OperatingAccountsTests(unittest.TestCase):
    def test_borrowing_and_owner_equity_are_not_distributable_operating_income(self):
        actor = SimpleNamespace(id=1, is_corporation=True)
        events = [dict(kind=kind, amount=amount, payer_id=payer, recipient_id=recipient, detail=detail)
                  for kind, amount, payer, recipient, detail in [
                      ('bank_loan', 1000, None, 1, {}), ('owner_financing', 500, 2, 1, {}),
                      ('spot_sale', 30, 3, 1, {}), ('input_consumed', 10, 1, None, {}),
                      ('scrip_wage', 6, 1, 4, {}), ('wage_arrears_accrued', 4, 1, 5, {}),
                      ('owner_salary', 3, 1, 2, {}), ('bank_loan_repayment', 100, 1, None, {'interest_paid': 2})]]
        self.assertEqual(operating_result(events, actor), 5)

    def test_rent_is_personal_income_and_principal_repayment_is_not_profit(self):
        actor = SimpleNamespace(id=1, is_corporation=False)
        events = [dict(kind='rent', amount=10, payer_id=2, recipient_id=1),
                  dict(kind='bank_loan', amount=100, payer_id=None, recipient_id=1),
                  dict(kind='owner_loan_repayment', amount=50, payer_id=3, recipient_id=1)]
        self.assertEqual(operating_result(events, actor), 10)
