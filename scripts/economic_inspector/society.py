"""Per-person snapshots and small trends for distribution, hunger and lineage views."""
from collections import Counter, defaultdict
from math import ceil

from goods import Goods
from scripts.economic_inspector.holdings import holdings, identity, money_totals


def inequality(values):
    ordered = sorted(values)
    count, total = len(ordered), sum(ordered)
    if not count:
        return dict(count=0, total=0, median=None, gini=None, top10_share=None, negative=0)
    negative = sum(x < 0 for x in ordered)
    gini = (2 * sum((i + 1) * x for i, x in enumerate(ordered)) / (count * total)
            - (count + 1) / count) if total > 0 and not negative else None
    middle = count // 2
    median = ordered[middle] if count % 2 else (ordered[middle - 1] + ordered[middle]) / 2
    # Net wealth may be negative: concentration is a share of positive holdings,
    # while signed balances and negative counts remain fully visible.
    positive = sum(max(0, x) for x in ordered)
    share = sum(max(0, x) for x in ordered[-ceil(count / 10):]) / positive if positive else None
    return dict(count=count, total=total, median=median, gini=gini, top10_share=share, negative=negative)


def earned_receipts(events, ident):
    from economy.operating_accounts import operating_result
    from types import SimpleNamespace
    result = defaultdict(lambda: defaultdict(float))
    recognized = {'wage', 'rent', 'crop_share_rent', 'owner_salary', 'dividend',
                  'spot_sale', 'contract_delivery', 'market_sale_cash_receipt'}
    for event in events:
        if event['recipient_id'] != ident or event['kind'] not in recognized:
            continue
        detail, kind = event.get('detail', {}), event['kind']
        if kind == 'spot_sale' and detail.get('seller_account_tile', event['tile']) != event['tile']:
            continue
        result[event['currency'] or 'unknown'][kind] += detail.get('cash_receipt', detail.get('seller_receipt', event['amount'])) if kind == 'spot_sale' else event['amount']
    currencies = {e['currency'] or 'unknown' for e in events} | set(result)
    return {unit: dict(earned=sum(result[unit].values()), sources=dict(result[unit]),
                operating_balance=operating_result([e for e in events if (e['currency'] or 'unknown') == unit],
                                                  SimpleNamespace(id=ident, is_corporation=False)))
            for unit in currencies}


def nutrition(actor, turn):
    from nutrition import effective_calorie_need, INITIAL_RESERVE_KCAL
    return dict(deficit=actor.calorie_deficit_kcal, hungry_steps=actor.hungry_steps,
                reserve=actor.energy_reserve_kcal, initial_reserve=INITIAL_RESERVE_KCAL,
                need=effective_calorie_need(actor),
                eaten=actor.last_calories_eaten if getattr(actor, 'food_consumed_turn', None) == turn else None,
                food=actor.inv_get(Goods.food, 0) + actor.inv_get(Goods.prepared_food, 0),
                employer=getattr(getattr(actor, 'employer', None), 'id', None),
                in_workhouse=bool(getattr(actor, 'in_workhouse', False)),
                striking=bool(getattr(actor, 'is_striking', False)),
                revolting=bool(getattr(actor, 'in_revolt', False)))


def politics(catalog, evidence):
    result = []
    for tile in catalog.nation.tiles:
        last = lambda name, default: (getattr(tile, name, ()) or [default])[-1]
        unrest = last('unrest_log', {})
        result.append(dict(tile=tile.name, energy=last('protest_energy_log', 0),
            realized_stage=unrest.get('stage', 'not recorded'), event=unrest,
            grievances=last('grievance_sources_log', {}),
            factions=[dict(name=f.name, kind=f.kind, members=sorted(f.membership),
                           support=f.support, grievance=f.total_grievance(), sources=dict(f.grievances))
                      for f in getattr(getattr(tile, 'factions', None), 'factions', {}).values()],
            legitimacy=getattr(catalog.nation, 'legitimacy', None),
            commons_access=getattr(getattr(tile, 'tenure', None), 'commons_access', None),
            food_quote=tile.recipes.get(Goods.food, {}).get('price'),
            evidence=evidence.politics.get(tile.name, [])))
    return result


def capture(catalog, evidence, by_actor, ancestry):
    turn = catalog.server.turn
    rows = holdings(catalog)
    people = []
    for ident in sorted(catalog.members):
        row = rows[ident]
        if row['sector'] != 'agents' or not row['alive']:
            continue
        actor = catalog.actors[ident]
        row['nutrition'] = nutrition(actor, turn)
        row['income'] = earned_receipts(by_actor.get(ident, ()), ident)
        row['evidence'] = evidence.people.get(ident, [])
        people.append(row)
        parent, seen = actor, set()
        while parent is not None and parent.id not in seen:
            seen.add(parent.id)
            ancestry[parent.id] = identity(parent)
            parent = getattr(parent, 'parent', None)
    stats = {}
    currencies = set(money_totals(rows))
    for unit in sorted(currencies):
        stats[unit] = {key: inequality([p['accounts'].get(unit, {}).get(field, 0) for p in people])
                       for key, field in [('money', 'liquid'), ('wealth', 'net'), ('debt', 'debt')]}
        stats[unit]['income'] = inequality([p['income'].get(unit, {}).get('earned', 0) for p in people])
    hungry = [p for p in people if p['nutrition']['deficit'] > 0]
    money = money_totals(rows)
    from forex import audit_currency_total
    for unit, values in money.items():
        values['conserved_total'] = audit_currency_total(catalog.server.tiles, unit)
        values['banks'] = [dict(currency=catalog.bank_currencies[ident], capital=bank.capital,
            backing_cash=bank.equity, fx_pool=bank.fx_pool,
            reserves=dict(bank.foreign_reserves), deposits=bank.total_deposits, loans=bank.total_liabilities)
            for ident, bank in catalog.banks.items() if catalog.nation.name in catalog.bank_locations[ident]]
    summary = dict(money=money, distributions=stats, hunger=dict(
        underfed=len(hungry), people=len(people), deficit=sum(p['nutrition']['deficit'] for p in people),
        low_reserve=sum(p['nutrition']['reserve'] < p['nutrition']['initial_reserve'] / 4 for p in people),
        mean_reserve=sum(p['nutrition']['reserve'] for p in people) / max(1, len(people))),
        unrest={p['tile']: dict(energy=p['energy'], stage=p['realized_stage']) for p in politics(catalog, evidence)})
    # Persons who died or left still retain this turn's meal/access evidence.
    remaining = [dict(id=i, evidence=e) for i, e in evidence.people.items()
                 if i not in {p['id'] for p in people}]
    detail = dict(turn=turn, people=people, holders=[r for r in rows.values() if r['domestic']],
                  politics=politics(catalog, evidence), estates=evidence.estates, departed=remaining)
    return summary, detail
