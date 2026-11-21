"""Exercise native deposit interest with shared banks and capped payout orders."""
import argparse
import json
from pathlib import Path
import subprocess
from native_snapshot import read_snapshot, write_snapshot


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--executable', type=Path, default=Path('tmp/native-game/coc-native'))
    args = parser.parse_args()
    from sim_server.sim_server import SimServer
    from simulation_semantics import canonical_state
    from world_config import GAMEPLAY_FLAGS_VERSION, resolve_gameplay_flags
    from goods import Goods
    from econsim_trade_money import Loan
    server = SimServer(seed=4243, terrain_seed=4243, nation_seed=4243,
                       topology='hex', gameplay_profile='core',
                       gameplay_flags=resolve_gameplay_flags(profile='core'), trace_enabled=False)
    banks = []
    for tile in server.tiles:
        if tile.bank is not None and tile.bank not in banks:
            banks.append(tile.bank)
    members = {bank: [a for tile in server.tiles if tile.bank is bank for a in tile.agents] for bank in banks}
    for i, bank in enumerate(banks):
        people = members[bank]
        bank.capital = [0.01, 10, 1000][i % 3]
        bank.base_deposit_interest_rate = 0.05
        # Insertion order intentionally differs from canonical dictionary sorting.
        bank.deposits.clear()
        for j, person in enumerate(reversed(people[:4])):
            bank.deposits[person] = (j + 1) * 1000.0
            person.cash = 500.0 if i % 2 else 0
        bank.deposits[bank.gov.agent] = 1000.0
        bank.total_deposits = sum(bank.deposits.values())
        bank.loans = [Loan(bank, people[0], 1000.0, 0.01)]
    envelope = dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
                    seed=4243, turn=0, profile='core', flags=server.gameplay_flags.as_dict(),
                    goods=[dict(name=g.name, value=g.value) for g in Goods],
                    state=canonical_state(server.tiles, server.nations, extra={'turn': 0}))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    source = args.output.with_suffix('.input.coc')
    target = args.output.with_suffix('.native.coc')
    write_snapshot(source, envelope)
    result = subprocess.run([str(args.executable), 'bank-interest', str(source), str(target), '32'],
                            check=True, text=True, capture_output=True)
    expected = []
    for turn in range(1, 33):
        for bank in banks:
            expected.append(bank.PayDepositInterest(members[bank]))
    graph = read_snapshot(target)['state']['graph']
    objects = graph['objects']
    before = envelope['state']['graph']['objects']
    native_agents = {obj['fields']['id']: obj['fields'] for obj in objects if obj['type'] == 'agent.Agent'}
    root = dict(objects[graph['root']['ref']]['items'])
    native_banks = []
    for reference in objects[root['tiles']['ref']]['items']:
        tile = objects[reference['ref']]['fields']
        bank = objects[tile['_institutions']['ref']]['fields']['bank']
        if bank is not None and bank['ref'] not in native_banks:
            native_banks.append(bank['ref'])
    for bank, reference in zip(banks, native_banks, strict=True):
        fields = objects[reference]['fields']
        for name in ('capital', 'deposit_interest_rate', 'total_deposit_interest_paid', 'total_deposits'):
            if getattr(bank, name) != fields[name]:
                raise AssertionError(f'Bank {name}: {getattr(bank, name)} != {fields[name]}')
        if fields['deposits'] != before[reference]['fields']['deposits']:
            raise AssertionError('Deposit dictionary identity changed')
        for person in bank.deposits:
            if person.cash != native_agents[person.id]['cash']:
                raise AssertionError(f'Interest cash differs for {person.id}')
    from check_native_trace import check as check_trace
    trace = check_trace(str(target) + '.records.jsonl')
    report = dict(native=json.loads(result.stdout), trace=trace, banks=len(banks), steps=32,
                  bank_balances_and_actor_cash_equal=True, total_paid=sum(expected),
                  coverage='Isolated deposit-interest settlement, including shared banks and public depositors.')
    args.output.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
