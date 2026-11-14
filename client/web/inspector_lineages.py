"""Build lazy family histories from recorded people; never load a simulation."""
import json
from collections import defaultdict
from pathlib import Path

from scripts.economic_inspector.export import write_data


def lineage_roots(ancestry):
    parents = {p['id']: p['parent'] for p in ancestry}
    roots = {}
    for ident in parents:
        chain, current = set(), ident
        while parents.get(current) is not None:
            if current in chain:
                raise ValueError('Cyclic parent lineage')
            chain.add(current)
            current = parents[current]
        roots[ident] = current
    return roots


def export_lineages(directory, overview):
    directory = Path(directory)
    ancestry = {p['id']: p for p in overview['ancestry']}
    roots = lineage_roots(overview['ancestry'])
    histories = {}
    for ident, root in roots.items():
        histories.setdefault(root, dict(root=root, name=ancestry.get(root, {}).get('name', f'Family #{root}'),
            members=[], turns=[], estates=[]))['members'].append(ident)
    for filename in sorted((directory/'society').glob('*.json'), key=lambda p: int(p.stem)):
        detail = json.loads(filename.read_text())
        if 'holders' in detail:
            # The same living person also appears in people. Holder tables need
            # identity and balances, not a second copy of all their source events.
            fields = {'id', 'name', 'sector', 'currency', 'domestic', 'tile', 'accounts'}
            detail['holders'] = [{k: v for k, v in holder.items() if k in fields} for holder in detail['holders']]
            write_data(filename.with_suffix(''), detail,
                       f'window.EconomicInspectorData.society[{json.dumps(directory.name+":"+filename.stem)}]')
        totals = defaultdict(lambda: defaultdict(lambda: defaultdict(float)))
        members = defaultdict(list)
        for person in detail['people']:
            root = roots[person['id']]
            members[root].append(person['id'])
            for currency, accounts in person['accounts'].items():
                for key in ('net', 'liquid', 'debt'):
                    totals[root][currency][key] += accounts.get(key, 0)
            for currency, income in person['income'].items():
                totals[root][currency]['earned'] += income['earned']
        for root, history in histories.items():
            history['turns'].append(dict(turn=detail['turn'], members=members[root],
                accounts={c: dict(v) for c, v in totals[root].items()}))
        for event in detail['estates']:
            inputs = event.get('inputs', {})
            involved = {roots[i] for i in (inputs.get('decedent_id'), inputs.get('recipient_id'),
                                          inputs.get('new_owner_id')) if i in roots}
            for root in involved:
                histories[root]['estates'].append(dict(event, recorded_turn=detail['turn']))
    destination = directory/'lineages'
    destination.mkdir(exist_ok=True)
    for root, history in histories.items():
        write_data(destination/str(root), history,
                   f'window.EconomicInspectorData.lineages[{json.dumps(directory.name+":"+str(root))}]')
    overview['lineages'] = [dict(root=h['root'], name=h['name'], members=len(h['members'])) for h in histories.values()]
