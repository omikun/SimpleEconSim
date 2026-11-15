"""Pure local asking terms; tracing remains in the market owner."""
from read_observations import observed


def ask_terms(reference, stock, maximum, hungry, lower, upper):
    scarcity = 1.10 - .30 * max(0.0, min(1.0, stock / max(1, maximum)))
    urgency = max(0.0, 1.0 - .12 * hungry)
    multiplier = max(lower, min(upper, scarcity * urgency))
    return reference * multiplier, scarcity, urgency, multiplier


@observed
def household_baskets(region):
    """Preview the actual household order rule without withdrawing savings."""
    from abundance import enabled, household, household_plan
    from economy.credit_policy import accessible_deposits
    if not enabled(region):
        return {}
    bank = getattr(region, 'bank', None)
    return {a.id: household_plan(region, a, budget=max(0, a.cash) + accessible_deposits(bank, a))
            for a in region.agents if household(a)}


def funded_sales(region, seller, good, turn, price, *, baskets=None):
    """Actual household order previews and recent nonhousehold buyers.

    The same wallet funds the whole forecast, not a fresh balance every turn.
    An unfilled funded basket is evidence even before a first sale. Meals and
    other goods retain their reserved funds; forecasts cannot spend them twice.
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
    baskets = household_baskets(region) if baskets is None else baskets
    from economy.credit_policy import accessible_deposits
    cash = {}
    for ident in quantities.keys() | baskets.keys():
        if ident not in buyers:
            continue
        budget = max(0, buyers[ident].cash) + accessible_deposits(bank, buyers[ident])
        if ident in baskets:
            basket = baskets[ident]
            order = basket.get(good, {})
            quantities[ident] = order.get('quantity', 0) if order.get('limit', 0) >= price else 0
            budget -= sum(row['quantity'] * row['limit'] for g, row in basket.items() if g != good)
        if quantities[ident] > 0:
            cash[ident] = max(0, budget)
    return (sum(min(quantities[i], cash[i] / price) for i in cash) if price > 0 else 0,
            sum(cash.values()))
