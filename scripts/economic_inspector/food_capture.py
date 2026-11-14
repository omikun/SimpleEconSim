"""Fill legacy physical food legs from their existing mutation-point evidence."""


def market_food(flows, event, catalog, tile):
    if event['kind'] != 'spot_sale' or event['good'] not in ('food', 'prepared_food'):
        return
    if (event['payer_id'] not in catalog.members and event['recipient_id'] not in catalog.members
            and getattr(tile, 'owner_nation', None) is not catalog.nation):
        return
    source = catalog.food_node(event['recipient_id'], tile) or 'unattributed'
    target = catalog.food_node(event['payer_id'], tile) or 'unattributed'
    public = event['detail'].get('public_buyer')
    if public in ('charity', 'government'):
        target = ('charities' if public == 'charity' else 'government food')
        if getattr(tile, 'owner_nation', None) is not catalog.nation:
            target = 'rest of world'
    flows.add(source, target, event['quantity'], 'food market purchase', event['good'])


def trace_food(flows, region, event, catalog):
    kind = event.get('kind')
    inputs = event.get('inputs') or {}
    domestic = getattr(region, 'owner_nation', None) is catalog.nation
    if kind == 'government_food_aid_recipient':
        flows.add('government food' if domestic else 'rest of world',
                  catalog.food_node(inputs['agent_id'], region), inputs['units'], 'government food aid', 'food')
    elif kind == 'emergency_food_levy':
        for row in inputs.get('donors', ()):
            flows.add(catalog.food_node(row['donor_id'], region),
                      'government food' if domestic else 'rest of world', row['units'], 'emergency levy', 'food')
    elif event.get('metric_id') == 'goods.provincial_relief':
        contract = inputs.get('transfer_contract') or {}
        def node(account):
            if not domestic:
                return 'rest of world'
            return 'cargo' if 'shipment' in account.get('type', '') else 'government food'
        if contract.get('good') == 'food':
            flows.add(node(contract.get('payer_account', {})), node(contract.get('payee_account', {})),
                      contract['amount'], kind, 'food')


def install_charity(observer):
    """Charity's legacy recipient trace is gated off when disk tracing is off."""
    from charity import Charity
    from goods import Goods
    original = Charity.distribute_food
    def distribute(charity, turn, agents, *, regions=None, trace_region=None):
        # Multi-site calls delegate to these same leaf calls; observe leaves once.
        leaf = not regions or len(regions) <= 1
        before = {a.id: a.inv_get(Goods.food, 0) for a in agents} if leaf else {}
        result = original(charity, turn, agents, regions=regions, trace_region=trace_region)
        if leaf:
            tile = regions[0] if regions else trace_region or observer.catalog.locations.get(charity.agent.id)
            domestic = getattr(tile, 'owner_nation', None) is observer.nation
            def capture():
                for actor in agents:
                    received = actor.inv_get(Goods.food, 0) - before[actor.id]
                    if received > 0:
                        observer.food.add('charities' if domestic else 'rest of world',
                            observer.catalog.food_node(actor.id, tile), received, 'charity food aid', 'food')
            observer.hooks.after(capture)
        return result
    observer.hooks.replace(Charity, 'distribute_food', distribute)
