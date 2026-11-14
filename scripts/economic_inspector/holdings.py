"""Read-only, currency-separated balance sheets; never call cached Agent.wealth."""
from collections import defaultdict

from goods import Goods
from scripts.economic_inspector.catalog import sector


def identity(actor):
    return dict(id=actor.id, name=getattr(actor, 'display_name', None) or
                getattr(actor, 'company_name', None) or actor.name(),
                parent=getattr(getattr(actor, 'parent', None), 'id', None),
                birth=actor.birth_round, alive=bool(actor.alive))


def wallets(actor, tile):
    unit = getattr(actor, 'home_currency', None) or getattr(tile, 'home_currency', None) or 'unknown'
    # FX wallets are distinct from cash, including any not-yet-decash-ed home
    # currency wallet. Copy first: forex.fx_wallets would allocate model state.
    values = dict(getattr(actor, 'wallets', None) or {})
    values[unit] = values.get(unit, 0) + float(actor.cash)
    return unit, values


def balance_sheet(actor, tile, catalog, obligations=()):
    unit, cash = wallets(actor, tile)
    values = defaultdict(lambda: defaultdict(float))
    for currency, amount in cash.items():
        values[currency]['cash'] += amount
    for currency, amount in catalog.deposits(actor).items():
        values[currency]['deposits'] += amount
    for loan in getattr(actor, 'loans', ()):
        currency = catalog.bank_currencies.get(id(loan.bank), getattr(loan.bank, 'home_currency', None) or 'unknown')
        values[currency]['bank_debt'] += max(0, loan.principle - loan.principle_paid)
    for key, attr in [('store_debt', 'company_debt'), ('wage_debt', 'wage_arrears_balance'),
                      ('tax_debt', 'tax_arrears')]:
        amount = getattr(actor, attr, 0) or 0
        if isinstance(amount, (int, float)):
            values[unit][key] += max(0, amount)
    for claim in obligations:
        if claim.status == 'active':
            currency = getattr(claim, 'currency', None) or unit
            if claim.debtor_id == actor.id:
                values[currency]['obligation_debt'] += max(0, claim.balance)
            if claim.creditor_id == actor.id:
                values[currency]['claims'] += max(0, claim.balance)
    for firm in (getattr(actor, 'wage_claim_creditors', {}) or {}).values():
        values[unit]['claims'] += (getattr(firm, 'wage_arrears_by_worker', {}) or {}).get(actor.id, 0)
    for good, recipe in getattr(tile, 'recipes', {}).items():
        if isinstance(good, Goods) and good not in (Goods.none, Goods.gov):
            values[unit]['inventory'] += max(0, actor.inv_get(good, 0)) * max(0, recipe.get('price', 0))
    for amounts in values.values():
        amounts['liquid'] = amounts['cash'] + amounts['deposits']
        amounts['debt'] = sum(amounts[k] for k in ('bank_debt', 'store_debt', 'wage_debt', 'tax_debt', 'obligation_debt'))
        amounts['direct_net'] = amounts['liquid'] + amounts['inventory'] + amounts['claims'] - amounts['debt']
        amounts['net'] = amounts['direct_net']
    return unit, {c: dict(v) for c, v in values.items()}


def holdings(catalog):
    obligations = {id(c): c for tile in catalog.server.tiles for c in getattr(tile, 'cash_obligations', ())}
    by_actor = defaultdict(list)
    for c in obligations.values():
        for ident in {c.debtor_id, c.creditor_id}:
            by_actor[ident].append(c)
    rows = {}
    # Include global counterparties for a currency-wide money total and owners
    # whose firms sit across a national boundary.
    for ident, actor in sorted(catalog.actors.items()):
        tile = catalog.locations[ident]
        unit, accounts = balance_sheet(actor, tile, catalog, by_actor[ident])
        rows[ident] = dict(**identity(actor), sector=sector(actor), currency=unit,
                           domestic=ident in catalog.members, tile=getattr(tile, 'name', None),
                           social_class=getattr(actor, 'social_class', 'unknown'), accounts=accounts,
                           owner=getattr(getattr(actor, 'owner', None), 'id', None), companies=[], land=[])
    for tile in catalog.server.tiles:
        for plot in getattr(getattr(tile, 'tenure', None), 'plots', ()):
            if plot.lord_id in rows:
                rows[plot.lord_id]['land'].append(dict(id=plot.plot_id, tile=tile.name, fraction=plot.fraction,
                    tenure=getattr(plot.tenure, 'value', str(plot.tenure))))
    for row in list(rows.values()):
        owner = rows.get(row['owner'])
        if row['sector'] != 'corporations' or owner is None or not row['alive']:
            continue
        owner['companies'].append(row['id'])
        for unit, accounts in row['accounts'].items():
            equity = max(0, accounts['direct_net'])
            target = owner['accounts'].setdefault(unit, dict(liquid=0, debt=0, direct_net=0, net=0))
            target['company_equity'] = target.get('company_equity', 0) + equity
            target['net'] += equity
    return rows


def money_totals(rows):
    totals = defaultdict(lambda: dict(world=0, domestic=0, sectors=defaultdict(float)))
    for row in rows.values():
        for unit, account in row['accounts'].items():
            amount = account.get('liquid', 0)
            totals[unit]['world'] += amount
            if row['domestic']:
                totals[unit]['domestic'] += amount
                totals[unit]['sectors'][row['sector']] += amount
    return {c: dict(v, sectors=dict(v['sectors'])) for c, v in totals.items()}
