"""Expose missing legs and scope changes instead of manufacturing balancing flows."""
from collections import defaultdict


def cash_bridge(before, after, flows):
    totals = defaultdict(lambda: defaultdict(float))
    for row in flows:
        totals[(row['currency'], row['source'])]['outflow'] += row['value']
        totals[(row['currency'], row['target'])]['inflow'] += row['value']
    rows=[]
    for currency in before['finances'].keys() | after['finances'].keys():
        sectors = before['finances'].get(currency, {}).keys() | after['finances'].get(currency, {}).keys()
        for sector in sectors - {'banks'}:
            opening=before['finances'].get(currency, {}).get(sector, {}).get('cash', 0)
            closing=after['finances'].get(currency, {}).get(sector, {}).get('cash', 0)
            amounts=totals[(currency,sector)]
            rows.append(dict(currency=currency,sector=sector,opening=opening,closing=closing,**amounts,
                residual=closing-opening-amounts['inflow']+amounts['outflow']))
    return rows


def debt_bridge(before, after, events, catalog):
    posted=defaultdict(lambda: defaultdict(float))
    for event in events:
        kind=event['kind'];unit=event['currency'] or 'unknown';detail=event['detail']
        if kind=='bank_loan' and event['recipient_id'] in catalog.members:
            posted[unit]['new_lending']+=event['amount']
        elif kind=='bank_loan_repayment' and event['payer_id'] in catalog.members:
            if 'principal_repaid' in detail:
                posted[unit]['principal_repaid']+=detail['principal_repaid']
                posted[unit]['interest_paid']+=detail.get('interest_paid',0)
            else:
                posted[unit]['repayment_without_principal_split']+=event['amount']
        elif kind=='bank_debt_writeoff' and (event['payer_id'] in catalog.members or event['recipient_id'] in catalog.members):
            posted[unit]['writeoffs']+=event['amount']
    rows={}
    for unit in before['finances'].keys() | after['finances'].keys():
        opening=sum(v.get('bank_debt',0) for v in before['finances'].get(unit,{}).values())
        closing=sum(v.get('bank_debt',0) for v in after['finances'].get(unit,{}).values())
        flow=posted[unit]
        rows[unit]=dict(opening=opening,closing=closing,**flow,
            other_change=closing-opening-flow['new_lending']+flow['principal_repaid']+flow['writeoffs'])
    return rows


def food_bridge(before, after, flows):
    net=defaultdict(float)
    for row in flows:
        net[row['source']]-=row['value'];net[row['target']]+=row['value']
    return [dict(store=store,opening=before['food'].get(store,0),closing=after['food'].get(store,0),
        net_posted=net[store],residual=after['food'].get(store,0)-before['food'].get(store,0)-net[store])
        for store in before['food'].keys() | after['food'].keys()]
