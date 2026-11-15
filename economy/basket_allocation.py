"""Pure basket allocation from complete immutable budget and stock observations.

Only arithmetic is reused across callers. No actor, region or live wallet is
retained, and every caller receives independent mutable order dictionaries.
"""
from functools import lru_cache


def allocate_basket(cash, resources, requests, choices):
    return orders_from_rows(basket_rows(cash, resources, requests, choices))


def orders_from_rows(rows):
    return {good: {'quantity': quantity, 'limit': limit, 'uses': list(uses)}
            for good, quantity, limit, uses in rows}


@lru_cache(maxsize=8192)
def basket_rows(cash, resources, requests, choices):
    remaining = cash
    orders = {}

    def add(good, wanted, reason, limit):
        nonlocal remaining
        quantity = min(max(0, int(wanted)), int((remaining + 1e-9) / limit))
        if quantity:
            row = orders.setdefault(good, {'quantity': 0, 'limit': limit, 'uses': []})
            row['quantity'] += quantity
            row['uses'].append(reason)
            remaining -= quantity * limit

    for good, target, subtract_prior, reason, limit in requests:
        wanted = target - orders.get(good, {}).get('quantity', 0) if subtract_prior else target
        add(good, wanted, reason, limit)
    discretionary = min(remaining, max(0.0, 0.25 * resources))
    spent = 0.0
    while True:
        best = None
        for good, saturation, held, limit, weighted_benefit in choices:
            position = held + orders.get(good, {}).get('quantity', 0)
            if position >= saturation:
                continue
            benefit = weighted_benefit / (1 + position)
            if benefit < limit or spent + limit > discretionary + 1e-9:
                continue
            score = benefit / limit
            if best is None or score > best[0]:
                best = score, good, limit
        if best is None:
            break
        _, good, limit = best
        add(good, 1, 'comfort_and_variety', limit)
        spent += limit
    return tuple((good, row['quantity'], row['limit'], tuple(row['uses']))
                 for good, row in orders.items())
