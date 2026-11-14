"""Verify an isolated control and attach measured performance to an inspector export."""
import argparse
import json
from pathlib import Path
from statistics import mean, median

from scripts.economic_inspector.export import offline_bundle, write_data


def finalize(root, run_id):
    root=Path(root)
    directory=root/run_id
    overview=json.loads((directory/'overview.json').read_text())
    control=json.loads((root/(run_id+'-control')/'control.json').read_text())
    a,b=overview['metadata'],control['metadata']
    for key in ('seed','mode','nation','currency','source_signature','initial_fingerprint','flags','settings','hash_seed'):
        if a[key]!=b[key]:raise ValueError('Unpaired control: '+key)
    if not a['source_unchanged'] or not b['source_unchanged']:raise ValueError('Runtime changed during recording')
    if len(overview['turns'])!=len(control['step_seconds']):raise ValueError('Control turn count differs')
    times=sorted(control['step_seconds'])
    validation=dict(turns=len(times),state_matches=a['final_state_signature']==b['final_state_signature'],
        rng_matches=a['gameplay_rng']==b['gameplay_rng'],control_mean_seconds=mean(times),
        control_median_seconds=median(times),control_p95_seconds=times[max(0,int(len(times)*.95+.999)-1)],
        control_maximum_seconds=max(times),control_first_ten_mean=mean(control['step_seconds'][:10]),
        control_last_ten_mean=mean(control['step_seconds'][-10:]),control_step_seconds=control['step_seconds'])
    overview['validation']=validation
    if (directory/'profile.json').exists():overview['profile']=json.loads((directory/'profile.json').read_text())
    # Metadata summaries also retain separate currencies, even if a company's
    # native wallet changed after a national boundary change.
    for company in overview['companies']:
        details=json.loads((directory/'companies'/f'{company["id"]}.json').read_text())
        totals={}
        for row in details['turns']:
            for unit,account in row['accounts_by_currency'].items():
                totals[unit]=totals.get(unit,0)+account['surplus']
        company['surplus_by_currency']=totals
        company.pop('surplus',None)
    write_data(directory/'overview',overview,f'window.EconomicInspectorData.runs[{json.dumps(run_id)}]')
    if not validation['state_matches'] or not validation['rng_matches']:
        raise ValueError('Recording changed the simulation; inspect canonical state before publishing')
    return overview


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--recordings',type=Path,required=True)
    p.add_argument('--run',required=True)
    p.add_argument('--export',type=Path)
    args=p.parse_args()
    overview=finalize(args.recordings,args.run)
    if args.export:offline_bundle(args.recordings,args.export)
    print(json.dumps(overview['validation'],indent=2))


if __name__=='__main__':main()
