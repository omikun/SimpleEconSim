"""Regional sales observations shared while livelihood choices remain read-only."""
from read_observations import financial_observed, observed


@financial_observed
def reachable_sales(region, good):
    recent = list(getattr(region, 'sold_log', {}).get(good, []))[-6:]
    weights = list(range(1, len(recent) + 1))
    sales = (sum(s * w for s, w in zip(recent, weights)) / sum(weights)
             if recent else 0.0)
    recipe = region.recipes[good]
    if not recipe.get('setup_good'):
        return sales
    buyers = {a.id: a for a in region.agents if getattr(a, 'alive', True)}
    funded = 0.0
    price = max(.001, float(recipe.get('price', 0.0)))
    for ident, plan in getattr(region, 'household_orders', {}).items():
        order = plan.get(good, {})
        buyer = buyers.get(ident)
        if buyer is not None and order.get('limit', 0) >= price:
            funded += min(order.get('quantity', 0), max(0, buyer.cash) / price)
    stocked = sum(a.inv_get(good, 0) for a in region.agents if getattr(a, 'alive', True))
    return max(sales, max(0.0, funded - stocked))


@observed
def input_supply(region, good):
    produced = list(getattr(region, 'production_log', {}).get(good, []))[-4:]
    sold = list(getattr(region, 'sold_log', {}).get(good, []))[-4:]
    if not (produced or sold):
        return None
    return max(sum(produced) / len(produced) if produced else 0.0,
               sum(sold) / len(sold) if sold else 0.0)
