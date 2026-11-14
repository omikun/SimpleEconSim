"""Campaign evidence rejects incomplete pairs and ignores empty index currencies."""
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from scripts.compare_economic_campaigns import compare


class EconomicCampaignMetricsTests(unittest.TestCase):
    def test_shared_treasury_bank_interest_posts_in_the_paying_district_and_turn(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, seal_turn
        from econsim_trade_money import Loan
        region, firm, *_ = firm_fixture()
        government = region.gov.agent
        government.cash = 0
        stale = SimpleNamespace(name='Other district', _last_turn=7, agents=[government])
        region._last_turn = 8
        region.bank._attached_regions = [stale, region]
        region.bank.deposits[government] = 100
        region.bank.total_deposits = 100
        loan = Loan(region.bank, firm, 100, .01)
        region.bank.loans = firm.loans = [loan]
        region.bank.total_liabilities = 100
        begin_turn(region, 8)
        paid = region.bank.PayDepositInterest(region.agents, trace_region=region)
        self.assertGreater(paid, 0)
        row = next(r for r in seal_turn(region, 8) if r['actor_id'] == government.id)
        self.assertAlmostEqual(row['cash_change'], round(paid, 2))
        self.assertEqual(row['unposted_cash_change'], 0)
        self.assertEqual(row['credit_operating_result'], 0)
        self.assertFalse(getattr(stale, 'economic_events', []))

    def test_migrant_elite_without_local_currency_keeps_foreign_wallet_labels(self):
        from agent import Agent
        from goods import Goods
        from scripts.elite_audit_observer import EliteAudit
        from scripts.audit_elite_long_run import aggregate
        actor = Agent(0)
        actor.output, actor.is_lord = Goods.food, True
        actor.home_currency = None
        actor.wallets = {'JPY': 20}
        region = SimpleNamespace(name='Frontier', home_currency=None, bank=None, recipes={})
        observer = EliteAudit.__new__(EliteAudit)
        observer.server = SimpleNamespace(turn=1, tiles=[region])
        observer.bank_currency, observer.first_seen = {}, {}
        row = observer.view(actor, region)
        self.assertEqual(row['currency'], 'unassigned')
        self.assertEqual(row['wallets'], {'JPY': 20})
        row['present'] = True
        result = aggregate([row, {**row, 'id': actor.id + 1, 'currency': 'JPY'}])
        self.assertEqual(result['lord']['currencies']['unassigned']['count'], 1)

    def campaign(self, folder, mode, *, output, profit):
        metadata = dict(mode=mode, initial_fingerprint='same', seed=1, topology='hex',
                        scenario=None, flags={}, source_signature='frozen')
        progress = [dict(turn=t, violations=[], metrics=dict(
            deaths={}, population=10, underfed=0, calorie_deficit=0,
            currencies={'local': dict(output_at_initial_quotes=output,
                                     recorded_operating_result=profit, sales_cash=10),
                        'unknown': dict(cash_accounts_checked=1)})) for t in range(1, 101)]
        folder.mkdir()
        (folder / 'summary.json').write_text(json.dumps(dict(metadata=metadata,
            turns_completed=100, source_unchanged=True, progress=progress, decisions={}, elapsed=1)))

    def test_nonmarket_account_currency_does_not_dilute_economic_indices(self):
        with tempfile.TemporaryDirectory() as tmp:
            active, off = Path(tmp) / 'active', Path(tmp) / 'off'
            self.campaign(active, 'active', output=2, profit=2)
            self.campaign(off, 'off', output=1, profit=1)
            result = compare(active, off)
            self.assertEqual(result['output_index'], 2)
            self.assertEqual(result['operating_relative_change'], .1)
            self.assertEqual(result['index_currencies']['production'], ['local'])
            self.assertTrue(result['better_on_all_gates'])
            saved = json.loads((active / 'summary.json').read_text())
            saved['progress'].pop(50)
            (active / 'summary.json').write_text(json.dumps(saved))
            with self.assertRaisesRegex(ValueError, 'every completed turn'):
                compare(active, off)

    def test_real_loan_issuance_and_posted_accounts_enter_diagnostics(self):
        from tests.elite_plan_fixture import firm_fixture
        from economy.actor_accounts import begin_turn, seal_turn
        from scripts.economic_campaign_metrics import measure
        region, company, *_ = firm_fixture()
        begin_turn(region, 1)
        self.assertEqual(region.bank.Borrow(1, company, 10, trace_region=region), 10)
        seal_turn(region, 1)
        events = [event for event in region.economic_events if event['turn'] == 1]
        metrics = measure(SimpleNamespace(tiles=[region], turn=1), events, {})
        row = metrics['currencies'][region.home_currency]
        self.assertEqual(row['bank_loan'], 10)
        self.assertGreater(row['cash_accounts_checked'], 0)
        self.assertEqual(row['unposted_cash_accounts'], 0)
