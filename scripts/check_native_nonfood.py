"""Reference comparison for native nonfood consumption and cached randomness."""
import json
import random
import subprocess
from native_snapshot import read_snapshot


def check(args, server):
    from demographics_consumption import consume_goods
    from random_cache import rand
    from goods import profession
    from types import SimpleNamespace
    from food_inventory import FoodInventory
    state_before = random.getstate()
    buffer_before, cursor_before = rand._buf[:], rand._idx
    inventories = {a.id: list(a.inventory) for tile in server.tiles for a in tile.agents}
    target = args.output.with_suffix('.nonfood.coc')
    result = subprocess.run([str(args.executable), 'nonfood', str(args.snapshot), str(target), '32'],
                            check=True, text=True, capture_output=True)
    for turn in range(1, 33):
        for tile in server.tiles:
            context = SimpleNamespace(source_region=tile, goods=tile.goods,
                                      recipes=tile.recipes, profession=profession)
            for person in tile.agents:
                if (person.alive and not person.is_corporation and not person.is_government
                        and not getattr(person, 'military_unit_id', None)):
                    consume_goods(context, person, 0, 0, 0)
    state = read_snapshot(target)['state']['graph']
    objects = state['objects']
    native_people = {o['fields']['id']: o['fields'] for o in objects if o['type'] == 'agent.Agent'}
    for tile in server.tiles:
        for person in tile.agents:
            actual = objects[native_people[person.id]['inventory']['ref']]['items']
            if list(person.inventory) != actual:
                raise AssertionError(f'Nonfood stock differs for actor {person.id}: {list(person.inventory)} != {actual}')
    root = dict(objects[state['root']['ref']]['items'])
    saved = root['python_rng']['tuple']
    if (saved[0], tuple(saved[1]['tuple']), saved[2]) != random.getstate():
        raise AssertionError('Nonfood RNG continuation differs')
    native_cache = next(o['fields'] for o in objects if o['type'] == 'random_cache.RandomCache')
    if native_cache['_idx'] != rand._idx:
        raise AssertionError('Random cache cursor differs')
    if objects[native_cache['_buf']['ref']]['items'] != rand._buf:
        raise AssertionError('Random cache values differ')
    for tile in server.tiles:
        for person in tile.agents:
            person.inventory = FoodInventory(inventories[person.id])
    random.setstate(state_before)
    rand._buf[:] = buffer_before
    rand._idx = cursor_before
    return json.loads(result.stdout)
