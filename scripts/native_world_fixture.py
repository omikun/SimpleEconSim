"""Shared real-world fixture for native phase reference comparisons."""


def create(seed):
    from sim_server.sim_server import SimServer
    from simulation_semantics import canonical_state
    from world_config import GAMEPLAY_FLAGS_VERSION
    from goods import Goods
    from food_inventory import FoodInventory
    server = SimServer(seed=seed, terrain_seed=seed, nation_seed=seed,
                       topology='hex', gameplay_profile='core', trace_enabled=False)
    # Add cases absent in the normal core seed, including partial meals and cargo.
    people = [a for tile in server.tiles for a in tile.agents
              if a.alive and not a.is_corporation and not a.is_government]
    for i, person in enumerate(people):
        person.inv_set(Goods.food, [0, 0.001, 1.125, 4.005, 400][i % 5])
        person.inv_set(Goods.prepared_food, [0, 1.125, 4.005][i % 3])
        person.energy_reserve_kcal = [0, 1000, 39999.5, 40000, 159999][i % 5]
        person.calorie_need_kcal = [1000, 1500, 2000][i % 3]
        person.consumption_multiplier = [1, 2.5, 8.0][i % 3]
        for good in (Goods.wood, Goods.furniture, Goods.cloth):
            person.inv_set(good, 12)
        if i % 7 == 0:
            person.is_trader = True
            person.inventory_foreign = FoodInventory([0] * len(person.inventory))
            person.inventory_export = FoodInventory([0] * len(person.inventory))
            person.inventory_foreign[Goods.food] = 1.125
            person.inventory_export[Goods.food] = 0.001
    snapshot = dict(schema_version=1, gameplay_flags_version=GAMEPLAY_FLAGS_VERSION,
                    seed=seed, turn=0, profile='core', flags=server.gameplay_flags.as_dict(),
                    goods=[dict(name=g.name, value=g.value) for g in Goods],
                    state=canonical_state(server.tiles, server.nations, extra={'turn': 0}))
    return server, people, snapshot
