"""Pure local asking terms; tracing remains in the market owner."""
from read_observations import financial_observed


def ask_terms(reference, stock, maximum, hungry, lower, upper):
    scarcity = 1.10 - .30 * max(0.0, min(1.0, stock / max(1, maximum)))
    urgency = max(0.0, 1.0 - .12 * hungry)
    multiplier = max(lower, min(upper, scarcity * urgency))
    return reference * multiplier, scarcity, urgency, multiplier


@financial_observed
def household_baskets(region):
    """Preview the actual household order rule without withdrawing savings."""
    from abundance import enabled, household, household_plan
    from economy.credit_policy import accessible_deposits
    if not enabled(region):
        return {}
    bank = getattr(region, 'bank', None)
    return {a.id: household_plan(region, a, budget=max(0, a.cash) + accessible_deposits(bank, a))
            for a in region.agents if household(a)}


@financial_observed
def _recent_sales(region, turn):
    latest, quantities = {}, {}
    for event in getattr(region, 'economic_events', ()):
        if event['kind'] != 'spot_sale' or not turn - 4 <= event['turn'] < turn:
            continue
        good, event_turn = event['good'], event['turn']
        if good not in latest or event_turn > latest[good]:
            latest[good], quantities[good] = event_turn, {}
        if event_turn == latest.get(good):
            buyers = quantities[good]
            ident = event['payer_id']
            buyers[ident] = buyers.get(ident, 0) + event['quantity']
    return quantities


@financial_observed
def _buyers(region):
    return {a.id: a for a in getattr(region, 'agents', ()) if getattr(a, 'alive', True)}


def funded_sales(region, seller, good, turn, price, *, baskets=None):
    """Actual household order previews and recent nonhousehold buyers.

    The same wallet funds the whole forecast, not a fresh balance every turn.
    An unfilled funded basket is evidence even before a first sale. Meals and
    other goods retain their reserved funds; forecasts cannot spend them twice.
    """
    quantities = dict(_recent_sales(region, turn).get(good.name, {}))
    bank = getattr(region, 'bank', None)
    buyers = _buyers(region)
    baskets = household_baskets(region) if baskets is None else baskets
    from economy.credit_policy import accessible_deposits
    cash = {}
    for ident in quantities.keys() | baskets.keys():
        if ident not in buyers or buyers[ident] is seller:
            continue
        if ident in baskets:
            basket = baskets[ident]
            order = basket.get(good, {})
            quantities[ident] = order.get('quantity', 0) if order.get('limit', 0) >= price else 0
        if quantities[ident] <= 0:
            continue
        budget = max(0, buyers[ident].cash) + accessible_deposits(bank, buyers[ident])
        if ident in baskets:
            budget -= sum(row['quantity'] * row['limit'] for g, row in basket.items() if g != good)
        cash[ident] = max(0, budget)
    return (sum(min(quantities[i], cash[i] / price) for i in cash) if price > 0 else 0,
            sum(cash.values()))
