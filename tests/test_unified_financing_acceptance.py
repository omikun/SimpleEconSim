"""Twenty paired complete-turn financing decisions, including refusals and losses."""
from collections import Counter
from dataclasses import replace
import json
import os
from pathlib import Path
import unittest
from tests.elite_economic_cases import EconomicCase
from tests.elite_economic_acceptance import compare_case


def cases():
    base = EconomicCase('base', 'credit', 2100, cash=0, wage=2, output_price=20,
                        buyer_cash=500, demand=2, turns=4, food_price=1)
    rows = [replace(base, name=f'profitable_credit_{i}', seed=2100+i, cash=i,
                    wage=2+i*.25) for i in range(4)]
    rows += [replace(base, name=name, family='loss_window', seed=2104+i, **terms)
             for i, (name, terms) in enumerate([
                 ('nineteen_losses', {'loss_turns':19, 'output_price':3}),
                 ('twenty_losses', {'loss_turns':20, 'output_price':3}),
                 ('profitable_recovery_after_twenty_losses', {'loss_turns':20}),
                 ('frozen_bank', {'frozen':True})])]
    rows += [replace(base, name=name, family='deposits_debt_timing', seed=2108+i, **terms)
             for i, (name, terms) in enumerate([
                 ('savings_before_new_debt', {'deposits':30}),
                 ('existing_loan_and_cash', {'debt':30, 'cash':5}),
                 ('existing_loan_and_savings', {'debt':30, 'deposits':20}),
                 ('opening_output_cannot_fund_earlier_input_market',
                  {'frozen':True, 'initial_outputs':1})])]
    rows += [replace(base, name=name, family='work_coordination', seed=2112+i, **terms)
             for i, (name, terms) in enumerate([
                 ('work_from_existing_inputs', {'cash':10, 'initial_inputs':4}),
                 ('no_observed_buyers', {'cash':20, 'demand':0, 'buyer_cash':0}),
                 ('negative_material_return', {'cash':20, 'output_price':1}),
                 ('no_complete_batch', {'cash':20, 'supply':1})])]
    rows += [replace(base, name=name, family='market_constraints', seed=2116+i, **terms)
             for i, (name, terms) in enumerate([
                 ('unfunded_buyer', {'cash':10, 'buyer_cash':0}),
                 ('partial_source_stock', {'cash':10, 'supply':3}),
                 ('larger_workforce', {'cash':10, 'workers':4, 'demand':4}),
                 ('delayed_obligation', {'cash':10, 'obligation':5})])]
    return rows


def twenty_decisions():
    rows = [compare_case(case) for case in cases()]
    assert len(rows) == len({r['case']['name'] for r in rows}) == 20
    for row in rows:
        for mode in ('active', 'baseline'):
            observed = row[mode]
            assert observed['measured_turns'] == row['case']['turns'], row
            assert all(abs(x) < 1e-8 for x in observed['unposted_cash_change']), row
            assert abs(observed['aggregate_cash_change']) < 1e-7, row
    for row in rows[:4]:
        assert row['active']['first_input_quantity'] > 0, row
        assert row['active']['closing']['bank_principal'] > 0, row
    return dict(schema_version=1, decisions_checked=20,
                families=dict(Counter(r['case']['family'] for r in rows)),
                outcomes=dict(Counter(r['outcome'] for r in rows)), decisions=rows)


class UnifiedFinancingAcceptanceTests(unittest.TestCase):
    def test_twenty_complete_turn_financing_decisions(self):
        report = twenty_decisions()
        output = os.environ.get('UNIFIED_FINANCING_REPORT')
        if output:
            Path(output).parent.mkdir(parents=True, exist_ok=True)
            Path(output).write_text(json.dumps(report, indent=2, allow_nan=False) + '\n')
