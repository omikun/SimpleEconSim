"""Regional crop indexes, shared only while economic inputs are fixed."""
from read_observations import observed, observing


@observed
def living_actors(region):
    return {a.id: a for a in region.agents if a.alive}


@observed
def _by_operator(region):
    result = {}
    for farm in getattr(region, 'farms', {}).values():
        result.setdefault(farm['operator_id'], []).append(farm)
    return result


def operations_for(region, operator_id):
    if observing():
        return _by_operator(region).get(operator_id, ())
    return (f for f in getattr(region, 'farms', {}).values()
            if f['operator_id'] == operator_id)


@observed
def planting_demand(region):
    from agriculture import can_operate
    from households import human
    from nutrition import basic_food_units
    actors = living_actors(region)
    area = sum(f['area'] for f in region.farms.values()
               if can_operate(region, f, actors.get(f['operator_id'])))
    need = sum(basic_food_units(p) for p in actors.values() if human(p))
    return area, need
