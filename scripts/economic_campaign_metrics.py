"""Read-only campaign measurements, keeping model currencies separate."""
from collections import Counter, defaultdict
import hashlib
import json


def initial_fingerprint(server):
    rows = [(r.name, r.home_currency, getattr(r.bank, 'capital', None), getattr(r.bank, 'total_deposits', None),
             [(a.id, a.output.name, a.cash, list(a.inventory), a.is_lord, a.is_corporation)
              for a in sorted(r.agents, key=lambda a: a.id)]) for r in server.tiles]
    return hashlib.sha256(json.dumps(rows, sort_keys=True).encode()).hexdigest()


def measure(server, events, prices):
    people, firms, accounts, account_currencies, deaths = {}, {}, {}, {}, Counter()
    for region in server.tiles:
        deaths.update(getattr(region, 'deaths_by_cause_this_turn', {}))
        for actor in region.agents:
            if actor.is_corporation and not actor.is_lord:
                firms[actor.id] = actor, region
            elif not actor.is_corporation and not actor.is_government and actor.alive:
                people[actor.id] = actor
        accounts.update({row['actor_id']: row for row in getattr(region, 'actor_turn_accounts', ())
                         if row['turn'] == server.turn})
        account_currencies.update({row['actor_id']: region.home_currency
                                  for row in getattr(region, 'actor_turn_accounts', ())
                                  if row['turn'] == server.turn})
    currencies = defaultdict(lambda: defaultdict(float))
    production = Counter()
    for event in events:
        currency = event['currency'] or 'unknown'
        row = currencies[currency]
        if event['kind'] == 'production':
            production[event['good']] += event['quantity']
            value = event['quantity'] * prices.get((event['tile'], event['good']), 0)
            row['output_at_initial_quotes'] += value
            if event['recipient_id'] in firms:
                row['commercial_output_at_initial_quotes'] += value
        if event['payer_id'] in firms and event['kind'] in ('wage', 'scrip_wage', 'bank_loan_repayment',
                                                         'wage_arrears_accrued'):
            row[event['kind']] += event['amount']
        if event['recipient_id'] in firms and event['kind'] == 'bank_loan':
            row['bank_loan'] += event['amount']
    for ident, account in accounts.items():
        row = currencies[account_currencies[ident] or 'unknown']
        residual = abs(account.get('unposted_cash_change', 0))
        row['cash_accounts_checked'] += 1
        row['unposted_cash_accounts'] += residual > 1e-7
        row['absolute_unposted_cash_change'] += residual
    for ident, (firm, region) in firms.items():
        row = currencies[region.home_currency]
        row['commercial_firms'] += 1
        row['closed_firms'] += bool(getattr(firm, 'business_closed', False))
        row['staffed_firms'] += bool(firm.employees)
        row['cash_and_deposits'] += firm.cash + (region.bank.deposits.get(firm, 0) if region.bank else 0)
        row['bank_principal'] += sum(max(0, l.principle - l.principle_paid) for l in firm.loans)
        row['scrip_outstanding'] += max(0, firm.scrip_issued - firm.scrip_redeemed)
        row['wage_arrears'] += max(0, getattr(firm, 'wage_arrears_balance', 0))
        account = accounts.get(ident, {})
        row['recorded_operating_result'] += account.get('credit_operating_result', 0)
        row['sales_cash'] += account.get('sales_cash', 0)
        row['interest_paid'] += account.get('bank_interest_paid', 0)
    return dict(population=len(people), underfed=sum(a.calorie_deficit_kcal > 0 for a in people.values()),
                calorie_deficit=sum(max(0, a.calorie_deficit_kcal) for a in people.values()),
                deaths=dict(deaths), production_units=dict(production), currencies=dict(currencies))
