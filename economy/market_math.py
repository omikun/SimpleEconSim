"""Pure local asking terms; tracing remains in the market owner."""


def ask_terms(reference, stock, maximum, hungry, lower, upper):
    scarcity = 1.10 - .30 * max(0.0, min(1.0, stock / max(1, maximum)))
    urgency = max(0.0, 1.0 - .12 * hungry)
    multiplier = max(lower, min(upper, scarcity * urgency))
    return reference * multiplier, scarcity, urgency, multiplier


def funded_sales(region, seller, good, turn, price):
    """Recent observed buyers, capped by their accessible domestic funds.

    The same wallet funds the whole forecast, not a fresh balance every turn.
    Missing observations do not establish speculative demand.
    """
    events = [e for e in getattr(region, 'economic_events', ())
              if e['kind'] == 'spot_sale' and e['good'] == good.name
              and turn - 4 <= e['turn'] < turn]
    latest = max((e['turn'] for e in events), default=-1)
    quantities = {}
    for event in events:
        if event['turn'] == latest:
            ident = event['payer_id']
            quantities[ident] = quantities.get(ident, 0) + event['quantity']
    bank = getattr(region, 'bank', None)
    buyers = {a.id: a for a in getattr(region, 'agents', ())
              if a is not seller and getattr(a, 'alive', True)}
    cash = {i: max(0, buyers[i].cash) + (max(0, bank.deposits.get(buyers[i], 0))
            if bank and not bank.is_frozen else 0) for i in quantities if i in buyers}
    return (sum(min(quantities[i], cash[i] / price) for i in cash) if price > 0 else 0,
            sum(cash.values()))
