import unittest
from types import SimpleNamespace
from economy.operating_accounts import operating_result


class OperatingAccountsTests(unittest.TestCase):
    def test_late_previous_turn_entry_cannot_evict_current_turn_opening_events(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, record
        region, company, *_ = firm_fixture()
        begin_turn(region, 1)
        first = record(region, 'test_observation', turn=1, recipient_id=company.id)
        for _ in range(2100):
            record(region, 'test_observation', turn=1)
        record(region, 'test_observation', turn=0)
        self.assertIn(first, region.economic_events)

    def test_wallet_normalization_before_opening_is_not_a_second_cash_receipt(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, seal_turn
        from forex import decash_wallet, walletize
        region, company, *_ = firm_fixture()
        company.wallets = {region.home_currency: 20}
        decash_wallet(company, region.home_currency, trace_region=region, t=1)
        begin_turn(region, 1)
        walletize(company, region.home_currency, trace_region=region, t=1)
        row = next(r for r in seal_turn(region, 1) if r['actor_id'] == company.id)
        self.assertEqual(row['unposted_cash_change'], 0)
        self.assertEqual(row['fx_converted_in'], 0)
        self.assertEqual(row['fx_converted_out'], 40)
        self.assertEqual(row['wallet_transfer_out_by_currency'], {})
        self.assertEqual(row['wallet_transfer_in_by_currency'], {region.home_currency: 40})
        self.assertEqual(row['credit_operating_result'], 0)

    def test_preopening_receipt_is_income_without_being_counted_twice_as_cash(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, seal_turn
        from state_handler import transfer_cash
        region, company, _, _, tenant = firm_fixture()
        transfer_cash(tenant, company, 10, region=region, kind='rent',
                      record_event_kind='rent', turn=1)
        begin_turn(region, 1)
        row = next(r for r in seal_turn(region, 1) if r['actor_id'] == company.id)
        self.assertEqual(row['opening_cash'], 30)
        self.assertEqual(row['cash_change'], 0)
        self.assertEqual(row['posted_cash_change'], 0)
        self.assertEqual(row['unposted_cash_change'], 0)
        self.assertEqual(row['credit_operating_result'], 10)

    def test_cross_region_rent_counts_once_before_or_after_cash_opening(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, seal_turn
        from state_handler import transfer_cash
        source, _, _, _, tenant = firm_fixture()
        destination, company, *_ = firm_fixture()
        source.name, destination.name = 'Source', 'Destination'
        source.province = destination.province = SimpleNamespace(tiles=[source, destination])
        transfer_cash(tenant, company, 10, region=source, kind='rent',
                      record_event_kind='rent', turn=1)
        begin_turn(destination, 1)
        transfer_cash(tenant, company, 5, region=source, kind='rent',
                      record_event_kind='rent', turn=1)
        row = next(r for r in seal_turn(destination, 1) if r['actor_id'] == company.id)
        self.assertEqual(row['cash_change'], 5)
        self.assertEqual(row['posted_cash_change'], 5)
        self.assertEqual(row['unposted_cash_change'], 0)
        self.assertEqual(row['credit_operating_result'], 15)

    def test_remote_spot_sale_and_source_receipt_do_not_duplicate_profit(self):
        actor = SimpleNamespace(id=1, is_corporation=True)
        events = [dict(kind='spot_sale', amount=10, payer_id=2, recipient_id=1,
                       tile='Buyer', detail={'seller_account_tile': 'Seller', 'cash_receipt': 10}),
                  dict(kind='market_sale_cash_receipt', amount=10, payer_id=None,
                       recipient_id=1, tile='Seller')]
        self.assertEqual(operating_result(events, actor), 10)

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

    def test_company_rental_receipts_are_income_in_the_same_credit_accounts(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, seal_turn
        from economy.credit_policy import assessment
        from livelihood_access import assess_obligation, settle_obligations
        region, company, _, _, tenant = firm_fixture()
        company.credit_loss_turns = 20
        begin_turn(region, 1)
        assess_obligation(region, tenant.id, company.id, 'rent', 10, 1)
        settle_obligations(region, 1)
        row = next(r for r in seal_turn(region, 1) if r['actor_id'] == company.id)
        self.assertEqual(row['credit_operating_result'], 10)
        self.assertEqual(row['unposted_cash_change'], 0)
        self.assertTrue(assessment(region, company, 2)['profitable'])
