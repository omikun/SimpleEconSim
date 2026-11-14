"""Point-in-time censuses; shared banks and public stores are counted once."""
from collections import defaultdict
from goods import Goods
from scripts.economic_inspector.catalog import sector


def financial_stocks(catalog):
    stocks = defaultdict(lambda: defaultdict(lambda: defaultdict(float)))
    for ident in catalog.members:
        actor = catalog.actors[ident]
        group = sector(actor)
        unit = getattr(actor, 'home_currency', None) or getattr(catalog.locations[ident], 'home_currency', None) or 'unknown'
        stocks[unit][group]['cash'] += actor.cash
        for currency, amount in catalog.deposits(actor).items():
            stocks[currency][group]['deposits'] += amount
        for loan in getattr(actor, 'loans', ()):
            currency = catalog.bank_currencies.get(id(loan.bank), getattr(loan.bank, 'home_currency', None) or 'unknown')
            stocks[currency][group]['bank_debt'] += max(0, loan.principle - loan.principle_paid)
        stocks[unit][group]['wage_arrears'] += max(0, getattr(actor, 'wage_arrears_balance', 0))
        stocks[unit][group]['company_store_debt'] += max(0, getattr(actor, 'company_debt', 0))
    for ident, bank in catalog.banks.items():
        if catalog.nation.name not in catalog.bank_locations[ident]:
            continue
        unit = catalog.bank_currencies[ident]
        stocks[unit]['banks']['capital'] += bank.capital
        stocks[unit]['banks']['deposit_liabilities'] += bank.total_deposits
        stocks[unit]['banks']['loan_assets'] += bank.total_liabilities
    from sovereign_bonds import get_bond_market
    for bond in get_bond_market().bonds:
        if bond.issuer_nation == catalog.nation.name and bond.status == 'active':
            stocks[bond.currency or catalog.nation.currency]['government']['bond_debt'] += bond.principal
    return {c: {s: dict(v) for s, v in rows.items()} for c, rows in stocks.items()}


def food_stocks(catalog):
    """Mirror food_audit's physical pools with explicit located ownership."""
    from food_accounts import balance
    stores = defaultdict(float)
    seen_actors, institutions, routes, provinces = set(), {}, {}, {}
    tiles = [r for r in catalog.server.tiles if getattr(r, 'owner_nation', None) is catalog.nation]
    for tile in tiles:
        stores['government food'] += max(0, getattr(tile, 'granary_stock', 0))
        stores['farm stores'] += sum(balance(f) for f in getattr(tile, 'farms', {}).values())
        for institution in dict.fromkeys((getattr(tile, 'gov', None), getattr(tile, 'charity', None), catalog.nation.government)):
            if institution is not None:
                key = 'charities' if getattr(institution.agent, 'is_charity', False) else 'government food'
                stores[key] += institution.food_at(tile)
                institutions[id(institution)] = institution
        for route in tile._all_routes():
            routes[id(route)] = route
        province = getattr(tile, 'province', None)
        if province is not None:
            provinces[id(province)] = province
    for ident in catalog.members:
        actor = catalog.actors[ident]
        if ident in seen_actors:
            continue
        seen_actors.add(ident)
        node = {'agents': 'household stock', 'corporations': 'company food', 'government': 'government food'}.get(sector(actor), sector(actor))
        for wallet in ('inventory', 'inventory_export', 'inventory_foreign'):
            values = getattr(actor, wallet, ())
            for good in (Goods.food, Goods.prepared_food):
                if len(values) > good:
                    stores[node if wallet == 'inventory' else 'cargo'] += max(0, values[good])
        stores[node] += max(0, getattr(actor, 'emergency_food_units', 0))
        for destination, values in getattr(actor, 'parked_foreign', {}).items():
            target = catalog.server.by_name.get(destination)
            if getattr(target, 'owner_nation', None) is catalog.nation:
                stores['cargo'] += sum(max(0, values[g]) for g in (Goods.food, Goods.prepared_food) if len(values) > g)
    for route in routes.values():
        stores['cargo'] += sum(e[2] for e in [*route.pending, *route.in_transit] if e[1] in (Goods.food, Goods.prepared_food))
    stores['cargo'] += sum(s['units'] for p in provinces.values() for s in p.food_shipments)
    return {key: round(value, 6) for key, value in stores.items()}


def quote_prices(tiles):
    prices = defaultdict(list)
    for tile in tiles:
        for good, recipe in tile.recipes.items():
            if isinstance(good, Goods) and good not in (Goods.gov, Goods.none) and recipe.get('price', 0) > 0:
                prices[good.name].append(recipe['price'])
    return {g: sum(v)/len(v) for g, v in prices.items()}


def census(catalog, initial_people, initial_tiles):
    people = [catalog.actors[i] for i in catalog.members if sector(catalog.actors[i]) == 'agents' and catalog.actors[i].alive]
    fixed_tiles = [r for r in catalog.server.tiles if r.name in initial_tiles]
    cohort = [catalog.actors[i] for i in initial_people if i in catalog.actors and catalog.actors[i].alive]
    fixed_people = {a.id for r in fixed_tiles for a in r.agents if a.alive and sector(a) == 'agents'}
    return dict(tiles=sorted(r.name for r in catalog.nation.tiles), population=len(people),
                initial_cohort_alive=len(cohort), initial_territory_population=len(fixed_people),
                underfed=sum(getattr(a, 'calorie_deficit_kcal', 0) > 0 for a in people),
                finances=financial_stocks(catalog), food=food_stocks(catalog),
                prices=quote_prices(catalog.nation.tiles), fixed_territory_prices=quote_prices(fixed_tiles))
