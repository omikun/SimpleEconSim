"""Disjoint actor identities, institutional aliases and changing national scope."""
from collections import defaultdict


def sector(actor):
    if getattr(actor, 'is_government', False):
        return 'government'
    if getattr(actor, 'is_charity', False):
        return 'charities'
    return 'corporations' if getattr(actor, 'is_corporation', False) else 'agents'


class Catalog:
    def __init__(self, server, nation):
        self.server, self.nation = server, nation
        self.actors, self.locations, self.aliases, self.banks = {}, {}, {}, {}
        self.bank_locations = defaultdict(set)
        self.bank_currencies = {}
        self.members = set()
        for tile in server.tiles:
            domestic = getattr(tile, 'owner_nation', None) is nation
            for actor in [*tile.agents, *getattr(tile, 'unclaimed_estates', ())]:
                self.add_actor(actor, tile, domestic)
            for institution in (getattr(tile, 'gov', None), getattr(tile, 'charity', None)):
                if institution is not None:
                    self.add_actor(institution.agent, tile, domestic)
                    self.aliases[f'{tile.name}:institution:{institution.agent.id}'] = self.node(institution.agent.id)
            for purpose in ('reserve', 'aid'):
                self.aliases[f'{tile.name}:public:{purpose}'] = 'government food' if domestic else 'rest of world'
            for farm in getattr(tile, 'farms', {}).values():
                self.aliases[str(farm['id'])] = 'farm stores' if domestic else 'rest of world'
            bank = getattr(tile, 'bank', None)
            if bank is not None:
                self.banks[id(bank)] = bank
                self.bank_currencies.setdefault(id(bank), getattr(bank, 'home_currency', None) or tile.home_currency or 'unknown')
                self.bank_locations[id(bank)].add(getattr(getattr(tile, 'owner_nation', None), 'name', None))
                for actor in bank.deposits:
                    if actor.id not in self.actors:
                        self.add_actor(actor, tile, False)
        for owner in server.nations:
            self.add_actor(owner.government.agent, owner.tiles[0] if owner.tiles else None, owner is nation)
        self.aliases.update({str(key): self.node(key) for key in self.actors})

    def add_actor(self, actor, tile, domestic):
        self.actors[actor.id] = actor
        self.locations.setdefault(actor.id, tile)
        if domestic:
            self.members.add(actor.id)
            self.locations[actor.id] = tile

    def node(self, actor_id, tile=None):
        if actor_id is None:
            return 'unattributed'
        actor = self.actors.get(actor_id)
        if actor is None and tile is not None:
            actor = next((a for a in tile.agents if a.id == actor_id), None)
            if actor is not None:
                self.add_actor(actor, tile, getattr(tile, 'owner_nation', None) is self.nation)
        if actor is None:
            return 'unattributed'
        if actor_id not in self.members:
            return 'rest of world'
        return sector(actor)

    def food_node(self, identity, tile):
        if identity is None:
            return None
        if str(identity) in self.aliases:
            node = self.aliases[str(identity)]
            return {'agents': 'household stock', 'government': 'government food',
                    'corporations': 'company food'}.get(node, node)
        if str(identity).isdigit():
            return {'agents': 'household stock', 'government': 'government food',
                    'corporations': 'company food'}.get(self.node(int(identity), tile), self.node(int(identity), tile))
        if ':public:' in str(identity):
            return 'government food' if getattr(tile, 'owner_nation', None) is self.nation else 'rest of world'
        if any(str(f['id']) == str(identity) for f in getattr(tile, 'farms', {}).values()):
            return 'farm stores' if getattr(tile, 'owner_nation', None) is self.nation else 'rest of world'
        return 'unattributed'

    def deposits(self, actor):
        result = defaultdict(float)
        for bank in self.banks.values():
            currency = self.bank_currencies[id(bank)]
            result[currency] += bank.deposits.get(actor, 0)
        return dict(result)


def actor_view(actor, tile, catalog):
    """Cheap actual conditions; forecasts are captured separately at their source."""
    recipe = getattr(tile, 'recipes', {}).get(actor.output, {}) if tile else {}
    good = recipe.get('input')
    debt = defaultdict(float)
    for loan in getattr(actor, 'loans', ()):
        currency = catalog.bank_currencies.get(id(loan.bank), getattr(loan.bank, 'home_currency', None) or 'unknown')
        debt[currency] += max(0, loan.principle - loan.principle_paid)
    return dict(id=actor.id, name=getattr(actor, 'company_name', None) or f'Company {actor.id}',
                industry=actor.output.name, tile=getattr(tile, 'name', None),
                currency=getattr(actor, 'home_currency', None) or getattr(tile, 'home_currency', None),
                cash=float(actor.cash), deposits=catalog.deposits(actor), bank_debt=dict(debt),
                employees=len(actor.employees), desired_employees=actor.max_employees,
                wage=actor.wage, wage_arrears=getattr(actor, 'wage_arrears_balance', 0),
                input_good=getattr(good, 'name', None), inputs=actor.inv_get(good, 0) if good else 0,
                outputs=actor.inv_get(actor.output, 0), input_price=getattr(tile, 'recipes', {}).get(good, {}).get('price'),
                output_price=recipe.get('price'), loss_turns=getattr(actor, 'credit_loss_turns', 0),
                closed=bool(getattr(actor, 'business_closed', False)), alive=bool(actor.alive),
                bank_frozen=bool(getattr(getattr(tile, 'bank', None), 'is_frozen', False)))
