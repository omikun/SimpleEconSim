"""Compare paired source-stable campaigns using declared economic/household gates.

Flows accumulate over full turns; financial stocks are measured at the end.
Currency amounts are never added across currencies. Relative indices give each
observed currency equal weight and are reported alongside the original amounts.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
from statistics import mean

FLOWS = ('recorded_operating_result', 'sales_cash', 'commercial_output_at_initial_quotes',
         'output_at_initial_quotes', 'wage', 'scrip_wage', 'wage_arrears_accrued',
         'interest_paid', 'bank_loan_repayment')


def summarize(folder):
    source = json.loads((folder / 'summary.json').read_text())
    if source['turns_completed'] != 100 or not source['source_unchanged']:
        raise ValueError('Need 100 completed turns with unchanged source')
    if [row['turn'] for row in source['progress']] != list(range(1, 101)):
        raise ValueError('Need one observation for every completed turn')
    currencies, deaths = {}, Counter()
    for turn in source['progress']:
        metrics = turn['metrics']
        deaths.update(metrics['deaths'])
        for currency, row in metrics['currencies'].items():
            total = currencies.setdefault(currency, Counter())
            total.update({key: row.get(key, 0) for key in FLOWS})
    final = source['progress'][-1]['metrics']
    return dict(metadata=source['metadata'], currencies=currencies,
                final_currencies=final['currencies'], deaths=dict(deaths),
                final_population=final['population'],
                underfed_person_turns=sum(p['metrics']['underfed'] for p in source['progress']),
                calorie_deficit=sum(p['metrics']['calorie_deficit'] for p in source['progress']),
                world_violation_turns=sum(bool(p['violations']) for p in source['progress']),
                decisions=source['decisions'], elapsed=source['elapsed'])


def compare(active_folder, off_folder):
    active, off = summarize(active_folder), summarize(off_folder)
    for key in ('initial_fingerprint', 'seed', 'topology', 'scenario', 'flags', 'source_signature'):
        if active['metadata'][key] != off['metadata'][key]:
            raise ValueError('Unpaired campaigns: ' + key)
    currencies = sorted(set(active['currencies']) | set(off['currencies']))
    rows = {}
    for currency in currencies:
        aa, bb = active['currencies'].get(currency, {}), off['currencies'].get(currency, {})
        rows[currency] = {'active': aa, 'off': bb,
            'operating_change': aa.get('recorded_operating_result', 0) - bb.get('recorded_operating_result', 0),
            'output_change': aa.get('output_at_initial_quotes', 0) - bb.get('output_at_initial_quotes', 0)}
    # Normalize by business volume, not near-zero net profit (which can turn a
    # tiny baseline surplus into a misleading thousands-of-percent change).
    op_currencies = [c for c, r in rows.items() if any(
        r[mode].get('sales_cash', 0) > 0 for mode in ('active', 'off'))]
    output_currencies = [c for c, r in rows.items() if any(
        r[mode].get('output_at_initial_quotes', 0) > 0 for mode in ('active', 'off'))]
    op_index = mean(rows[c]['operating_change'] / max(1, abs(rows[c]['off'].get('sales_cash', 0)))
                    for c in op_currencies) if op_currencies else 0
    output_index = mean(rows[c]['active'].get('output_at_initial_quotes', 0) /
                        max(1, rows[c]['off'].get('output_at_initial_quotes', 0))
                        for c in output_currencies) if output_currencies else 1
    gates = dict(recorded_operating_result_improves=op_index > 0,
                 physical_output_value_not_lower=output_index >= 1,
                 final_population_not_lower=active['final_population'] >= off['final_population'],
                 starvation_deaths_not_higher=active['deaths'].get('starvation', 0) <= off['deaths'].get('starvation', 0),
                 food_access_not_worse=active['underfed_person_turns'] <= off['underfed_person_turns'],
                 no_world_currency_violations=active['world_violation_turns'] == off['world_violation_turns'] == 0)
    return dict(schema_version=3, active=active, off=off, by_currency=rows, operating_relative_change=op_index,
                index_currencies=dict(operating=op_currencies, production=output_currencies),
                output_index=output_index, gates=gates, better_on_all_gates=all(gates.values()),
                limits=['Recorded operating surplus is incomplete accounting, not audited net worth',
                        'Production uses common initial local quotes, including intermediate goods',
                        'Equal-weight currency indices are dimensionless, not currency conversion',
                        'Later RNG/event paths diverge; multiple seeds are required'])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--active', type=Path, required=True)
    parser.add_argument('--off', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = compare(args.active, args.off)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + '\n')
    print(json.dumps({key: result[key] for key in ('operating_relative_change', 'output_index', 'gates')}, indent=2))


if __name__ == '__main__':
    main()
