"""Balance-sheet definitions, concentration, source evidence and safe detail reads."""
import json
import os
from pathlib import Path
import unittest
from types import SimpleNamespace

from goods import Goods
from scripts.economic_inspector.catalog import Catalog
from scripts.economic_inspector.holdings import balance_sheet, holdings, money_totals
from scripts.economic_inspector.social_evidence import SocialEvidence
from scripts.economic_inspector.society import earned_receipts, inequality
from tests.test_nation_inspector import world, event


class SocietyInspectorTests(unittest.TestCase):
    @unittest.skipUnless(os.environ.get('INSPECTOR_RECORDING'), 'Set INSPECTOR_RECORDING for full-data acceptance')
    def test_recorded_people_reconcile_to_every_turn_summary_and_family_history(self):
        directory = Path(os.environ['INSPECTOR_RECORDING'])
        overview = json.loads((directory/'overview.json').read_text())
        family_totals = {}
        for filename in (directory/'lineages').glob('*.json'):
            history = json.loads(filename.read_text())
            for row in history['turns']:
                for unit, account in row['accounts'].items():
                    key = (row['turn'], unit)
                    family_totals[key] = family_totals.get(key, 0) + account['net']
        for row in overview['turns']:
            with self.subTest(turn=row['turn']):
                detail = json.loads((directory/'society'/f'{row["turn"]}.json').read_text())
                people = detail['people']; summary = row['snapshot']['society']
                self.assertEqual(len({p['id'] for p in people}), row['snapshot']['population'])
                self.assertEqual(sum(p['nutrition']['deficit'] > 0 for p in people), row['snapshot']['underfed'])
                self.assertEqual(len(people), summary['hunger']['people'])
                for unit, money in summary['money'].items():
                    self.assertAlmostEqual(money['domestic'], sum(p['accounts'].get(unit, {}).get('liquid', 0) for p in detail['holders']), places=5)
                    personal = sum(p['accounts'].get(unit, {}).get('net', 0) for p in people)
                    self.assertAlmostEqual(personal, summary['distributions'][unit]['wealth']['total'], places=5)
                    self.assertAlmostEqual(personal, family_totals.get((row['turn'], unit), 0), places=5)

    def test_even_unequal_zero_and_negative_distribution_definitions(self):
        self.assertAlmostEqual(inequality([5, 5, 5])['gini'], 0)
        self.assertAlmostEqual(inequality([0, 0, 0, 100])['gini'], .75)
        self.assertIsNone(inequality([0, 0])['gini'])
        self.assertIsNone(inequality([-10, 100])['gini'])
        self.assertEqual(inequality([-10, 100])['negative'], 1)
        self.assertEqual(inequality([-10, 100])['top10_share'], 1)

    def test_cash_fx_wallets_deposits_and_remaining_principal_stay_separate(self):
        server, nation, region, firm, worker, *_ = world()
        region.home_currency = 'USD'; worker.home_currency = 'USD'
        worker.cash = 10; worker.wallets = {'USD': 3, 'EUR': 8}
        region.bank.deposits[worker] = 5
        worker.loans = [SimpleNamespace(bank=region.bank, principle=20, principle_paid=12)]
        _, values = balance_sheet(worker, region, Catalog(server, nation))
        self.assertEqual(values['USD']['liquid'], 18)
        self.assertEqual(values['EUR']['liquid'], 8)
        self.assertEqual(values['USD']['bank_debt'], 8)
        self.assertEqual(worker.wallets, {'USD': 3, 'EUR': 8})

    def test_firm_equity_is_attributed_to_owner_once_and_is_not_money(self):
        server, nation, region, firm, worker, *_ = world()
        region.home_currency = 'USD'
        for actor in region.agents:
            actor.home_currency = 'USD'
        firm.owner = worker
        region.agents.append(firm)  # shared registry identity must not double count
        catalog = Catalog(server, nation)
        before = {ident: actor._cached_wealth for ident, actor in catalog.actors.items()}
        rows = holdings(catalog)
        firm_net = rows[firm.id]['accounts']['USD']['direct_net']
        account = rows[worker.id]['accounts']['USD']
        self.assertEqual(account['company_equity'], max(0, firm_net))
        self.assertEqual(account['net'], account['direct_net'] + max(0, firm_net))
        self.assertEqual(rows[worker.id]['companies'], [firm.id])
        self.assertAlmostEqual(money_totals(rows)['USD']['domestic'],
            sum(row['accounts'].get('USD', {}).get('liquid', 0) for row in rows.values()))
        self.assertEqual(before, {ident: actor._cached_wealth for ident, actor in catalog.actors.items()})

    def test_receipts_exclude_loans_deposits_and_inheritance_and_remote_duplicate_sales(self):
        events = [event('wage', recipient=7, amount=5), event('bank_loan', recipient=7, amount=50),
                  event('inheritance', recipient=7, amount=40), event('bank_withdrawal', recipient=7, amount=30),
                  event('spot_sale', recipient=7, amount=9)]
        events[-1]['detail'] = {'seller_account_tile': 'Elsewhere'}
        result = earned_receipts(events, 7)
        self.assertEqual(result['USD']['earned'], 5)
        self.assertEqual(result['USD']['sources'], {'wage': 5})

    def test_food_failure_and_unrest_are_source_events_not_inferred_from_closing_cash(self):
        server, nation, region, *_ = world()
        evidence = SocialEvidence(); catalog = Catalog(server, nation)
        original = dict(kind='food_purchase_result', subject={'buyer_id': 55},
                        inputs={'reason': 'no_food_offered', 'unfilled': 4})
        evidence.observe(region, original, catalog, lambda x: __import__('copy').deepcopy(x))
        self.assertEqual(evidence.people[55][0]['inputs']['reason'], 'no_food_offered')
        self.assertNotIn('tile', original)
        evidence.observe(region, dict(kind='unrest_roll', inputs={'energy': 9}, after='calm'), catalog, dict)
        self.assertEqual(evidence.politics[region.name][0]['after'], 'calm')
        foreign = SimpleNamespace(owner_nation=None)
        evidence.observe(foreign, original, catalog, dict)
        self.assertEqual(len(evidence.people[55]), 1)


if __name__ == '__main__':
    unittest.main()
