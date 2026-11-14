"""Observation accuracy and noninterference for the nation inspector."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest

from scripts.economic_inspector.catalog import Catalog
from scripts.economic_inspector.flows import Flows, money_event, company_accounts, resolve_nodes
from scripts.economic_inspector.food_capture import market_food
from scripts.economic_inspector.reconciliation import cash_bridge, debt_bridge
from scripts.economic_inspector.snapshots import financial_stocks, food_stocks
from tests.elite_plan_fixture import firm_fixture


def world():
    region, firm, worker, supplier, buyer = firm_fixture()
    nation = SimpleNamespace(name='Test nation', currency=region.home_currency, tiles=[region], government=region.gov)
    region.owner_nation = nation
    server = SimpleNamespace(tiles=[region], nations=[nation], by_name={region.name:region})
    return server, nation, region, firm, worker, supplier, buyer


def event(kind, payer=None, recipient=None, amount=10, **terms):
    return dict(kind=kind, payer_id=payer, recipient_id=recipient, amount=amount,
                currency='USD', detail={}, quantity=1, good=None, tile='Test', **terms)


class NationInspectorTests(unittest.TestCase):
    def test_founding_transfer_is_resolved_after_registration_without_rewriting_known_roles(self):
        server,nation,r,firm,worker,*_=world();catalog=Catalog(server,nation)
        e=event('owner_financing',payer=worker.id,recipient=firm.id)
        e.update(observer_nodes=('agents','unattributed'),observer_domestic=True)
        # The known payer role is a historical fact, even if it later changes.
        worker.is_corporation=True
        nodes=resolve_nodes(e,catalog)
        self.assertEqual(nodes,('agents','corporations'))
        flows=Flows();money_event(flows,e,catalog,r,nodes=nodes,included=True,domestic=True)
        self.assertEqual(flows.export()[0]['target'],'corporations')
        self.assertEqual(flows.export()[0]['value'],10)

    def test_loans_and_deposits_are_distinct_bank_cash_legs(self):
        server,nation,r,firm,*_=world();catalog=Catalog(server,nation);flows=Flows()
        money_event(flows,event('bank_loan',recipient=firm.id),catalog,r)
        money_event(flows,event('bank_deposit',payer=firm.id,amount=3),catalog,r)
        rows=flows.export()
        self.assertEqual([(x['source'],x['target'],x['value']) for x in rows],
                         [('banks','corporations',10),('corporations','banks',3)])
        self.assertEqual(company_accounts([event('bank_loan',recipient=firm.id)],firm)['surplus'],0)

    def test_foreign_to_foreign_events_do_not_enter_the_selected_nation(self):
        server,nation,r,firm,*_=world();catalog=Catalog(server,nation);flows=Flows()
        foreign=SimpleNamespace(owner_nation=object(),agents=[])
        money_event(flows,event('fx_conversion',payer=99999),catalog,foreign)
        self.assertEqual(flows.export(),[])

    def test_legacy_charity_food_purchase_has_known_buyer(self):
        server,nation,r,firm,worker,supplier,*_=world();catalog=Catalog(server,nation)
        e=event('spot_sale',recipient=supplier.id);e.update(good='food',quantity=4)
        e['detail']={'public_buyer':'charity','seller_receipt':10}
        cash,food=Flows(),Flows();money_event(cash,e,catalog,r);market_food(food,e,catalog,r)
        self.assertEqual(cash.export()[0]['source'],'charities')
        self.assertEqual(food.export()[0]['target'],'charities')
        self.assertEqual(food.export()[0]['value'],4)

    def test_scrip_is_an_expense_but_never_a_cash_ribbon(self):
        server,nation,r,firm,worker,*_=world();catalog=Catalog(server,nation);flows=Flows()
        e=event('scrip_wage',payer=firm.id,recipient=worker.id,amount=7)
        money_event(flows,e,catalog,r)
        self.assertEqual(flows.export(),[])
        self.assertEqual(company_accounts([e],firm)['surplus'],-7)

    def test_shared_government_food_store_and_actor_are_counted_once(self):
        server,nation,r,firm,*_=world()
        r.granary_stock=0
        r.gov.add_food(r,9-r.gov.food_at(r));r.gov.agent.inv_set(__import__('goods').Goods.food,3)
        catalog=Catalog(server,nation)
        self.assertEqual(food_stocks(catalog)['government food'],12)

    def test_deposits_are_labeled_in_the_bank_currency(self):
        server,nation,r,firm,*_=world();r.bank.home_currency='EUR';r.bank.deposits[firm]=11
        catalog=Catalog(server,nation)
        self.assertEqual(catalog.deposits(firm)['EUR'],11)
        self.assertEqual(financial_stocks(catalog)['EUR']['corporations']['deposits'],11)

    def test_membership_is_refreshed_after_expansion(self):
        server,nation,r,firm,*_=world()
        other,other_firm,*_=firm_fixture();other.name='New territory';other.owner_nation=None
        server.tiles.append(other);server.by_name[other.name]=other
        self.assertEqual(Catalog(server,nation).node(other_firm.id),'rest of world')
        other.owner_nation=nation;nation.tiles.append(other)
        self.assertEqual(Catalog(server,nation).node(other_firm.id),'corporations')

    def test_missing_cash_leg_and_debt_split_remain_visible(self):
        server,nation,r,firm,*_=world();catalog=Catalog(server,nation)
        before={'finances':{'USD':{'corporations':{'cash':0,'bank_debt':0}}}}
        after={'finances':{'USD':{'corporations':{'cash':12,'bank_debt':10}}}}
        flows=[dict(currency='USD',source='banks',target='corporations',value=10)]
        self.assertEqual(cash_bridge(before,after,flows)[0]['residual'],2)
        loans=debt_bridge(before,after,[event('bank_loan',recipient=firm.id)],catalog)['USD']
        self.assertEqual(loans['other_change'],0)

    def test_complete_normal_turn_keeps_canonical_state_and_rng(self):
        root=Path(__file__).resolve().parents[1]
        env=dict(os.environ,PYTHONPATH=str(root),PYTHONHASHSEED='0',
                 MPLCONFIGDIR='/private/tmp/engineering-mpl',SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy')
        with tempfile.TemporaryDirectory() as output:
            for extra in ([],['--control']):
                result=subprocess.run([sys.executable,'scripts/record_nation_economy.py','--turns','1',
                    '--output',output,*extra],cwd=root,env=env,capture_output=True,text=True,timeout=120)
                self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            observed=json.loads((Path(output)/'4243-active/overview.json').read_text())['metadata']
            control=json.loads((Path(output)/'4243-active-control/control.json').read_text())['metadata']
            for field in ('initial_fingerprint','final_state_signature','gameplay_rng','source_signature'):
                self.assertEqual(observed[field],control[field],field)
            self.assertTrue(observed['source_unchanged'])


if __name__=='__main__':unittest.main()
