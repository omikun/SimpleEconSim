"""Uniform transport orders settle through the ordinary auction cash writer."""
from goods import Goods


def settle_transport(region, agents, price, turn):
    from region_market import clear_discriminatory
    sellers = [dict(agent=a, quantity=a.ask_transport, limit_price=price)
               for a in agents if a.alive and a.ask_transport > 0]
    buyers = [dict(agent=a, quantity=a.bid_transport, limit_price=price)
              for a in agents if a.alive and a.bid_transport > 0]
    opening = {row['agent'].id: row['agent'].inv_get(Goods.transport, 0) for row in buyers}
    units, _, _ = clear_discriminatory(region, Goods.transport, price,
        sum(row['quantity'] for row in sellers), sum(row['quantity'] for row in buyers),
        [], agents, turn, local_orders=dict(sellers=sellers, buyers=buyers))
    for row in buyers:
        actor = row['agent']
        bought = actor.inv_get(Goods.transport, 0) - opening[actor.id]
        region.bought_log[actor.output][Goods.transport][-1] += bought
    return units
