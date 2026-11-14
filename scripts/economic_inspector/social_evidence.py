"""Copy source-owned nutrition, food access and political evidence, without inference."""
from collections import defaultdict

from goods import Goods


PERSON_KINDS = {'household_food_intake', 'food_purchase_result', 'commons_foraging',
                'dependent_food_inventory_transfer', 'household_food_transfer',
                'starvation_death_assessment'}
ESTATE_KINDS = {'estate_cash_allocated', 'estate_deposit_allocated', 'estate_inventory_allocated',
               'estate_company_inherited', 'bank_debt_inherited_by_heirs'}
POLITICAL_KINDS = {'grievance_sources', 'protest_energy_update', 'unrest_roll',
                   'takeover_decision', 'takeover_attempt_failed', 'repression_resolved',
                   'garrison_repels_takeover', 'mass_entertainment_pacification',
                   'workday_protest_energy_outcome'}


class SocialEvidence:
    def __init__(self):
        self.people = defaultdict(list)
        self.politics = defaultdict(list)
        self.estates = []

    def observe(self, region, event, catalog, plain):
        if getattr(region, 'owner_nation', None) is not catalog.nation:
            return
        kind = event.get('kind')
        if kind not in PERSON_KINDS | ESTATE_KINDS | POLITICAL_KINDS:
            return
        row = plain(event)
        row['tile'] = region.name
        if kind in ESTATE_KINDS:
            self.estates.append(row)
        elif kind in POLITICAL_KINDS:
            self.politics[region.name].append(row)
        else:
            subject, inputs = event.get('subject', {}), event.get('inputs', {})
            ident = subject.get('buyer_id') or inputs.get('agent_id') or inputs.get('child_id') or subject.get('id')
            try:
                ident = int(ident)
            except (ValueError, TypeError):
                return
            catalog.node(ident, region)
            actor = catalog.actors.get(ident)
            if kind == 'household_food_intake' and actor is not None:
                parent = getattr(actor, 'parent', None)
                row['context'] = dict(cash=actor.cash, deposits=catalog.deposits(actor),
                    food_quote=region.recipes.get(Goods.food, {}).get('price'),
                    parent=getattr(parent, 'id', None),
                    parent_food=parent.inv_get(Goods.food, 0) if parent else None,
                    employer=getattr(getattr(actor, 'employer', None), 'id', None),
                    in_workhouse=bool(getattr(actor, 'in_workhouse', False)))
            self.people[ident].append(row)
