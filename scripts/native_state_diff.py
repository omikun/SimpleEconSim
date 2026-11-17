"""Report every reachable native/reference graph difference without relying on row IDs."""
from collections import Counter, deque
import json


def graph_differences(expected, actual, *, sample_limit=50):
    left = expected['graph']['objects']
    right = actual['graph']['objects']
    queue = deque([(expected['graph']['root'], actual['graph']['root'], 'world')])
    pairs, reverse = {}, {}
    counts, samples = Counter(), []

    def mismatch(path, a, b, category='value'):
        # Group by owning field, preserving the full path in examples.
        counts[path.split('[', 1)[0] + ':' + category] += 1
        if len(samples) < sample_limit:
            samples.append(dict(path=path, category=category,
                                python=repr(a)[:500], native=repr(b)[:500]))

    def key(value, objects):
        if isinstance(value, dict) and set(value) == {'ref'}:
            obj = objects[value['ref']]
            fields = obj.get('fields', {})
            if obj['type'] == 'agent.Agent':
                return ('agent', fields['id'])
            if obj['type'] == 'micro.region.core.Region':
                return ('tile', fields['name'])
            # Immutable tuple keys can themselves be canonical objects.
            if obj['type'] == 'builtins.tuple':
                return ('tuple', tuple(key(item, objects) for item in obj['items']))
            return (obj['type'], json.dumps(fields, sort_keys=True))
        return json.dumps(value, sort_keys=True)

    while queue:
        a, b, path = queue.popleft()
        if isinstance(a, dict) and set(a) == {'ref'} and isinstance(b, dict) and set(b) == {'ref'}:
            x, y = a['ref'], b['ref']
            if x in pairs:
                if pairs[x] != y:
                    mismatch(path, a, b, 'alias')
                continue
            if y in reverse and reverse[y] != x:
                mismatch(path, a, b, 'alias')
                continue
            pairs[x], reverse[y] = y, x
            a, b = left[x], right[y]
            if a['type'] != b['type']:
                mismatch(path, a['type'], b['type'], 'object_type')
                continue
            fields = a.get('fields', {})
            if a['type'] == 'agent.Agent':
                path = f"agent({fields['id']})"
            elif a['type'] == 'micro.region.core.Region':
                path = f"tile({fields['name']})"
            if a['type'] in ('builtins.dict', 'collections.defaultdict'):
                first = {key(k, left): (k, v) for k, v in a['items']}
                second = {key(k, right): (k, v) for k, v in b['items']}
                for name in sorted(first.keys() | second.keys(), key=str):
                    if name not in first or name not in second:
                        mismatch(f'{path}.{name}', name in first, name in second, 'key')
                    else:
                        queue.append((first[name][0], second[name][0], f'{path}.{name}.key'))
                        queue.append((first[name][1], second[name][1], f'{path}.{name}'))
                # The canonical table sorts items but records true insertion order.
                queue.append((a.get('insertion_keys', []), b.get('insertion_keys', []), path + '.insertion_keys'))
            else:
                queue.append(({k: v for k, v in a.items() if k != 'id'},
                              {k: v for k, v in b.items() if k != 'id'}, path))
        elif isinstance(a, dict) and isinstance(b, dict):
            for name in sorted(a.keys() | b.keys()):
                if name not in a or name not in b:
                    mismatch(f'{path}.{name}', a.get(name), b.get(name), 'field')
                else:
                    queue.append((a[name], b[name], f'{path}.{name}'))
        elif isinstance(a, list) and isinstance(b, list):
            if len(a) != len(b):
                mismatch(path, len(a), len(b), 'length')
            for index, (x, y) in enumerate(zip(a, b)):
                queue.append((x, y, f'{path}[{index}]'))
        elif a != b:
            mismatch(path, a, b)
    return dict(equal=not counts, differences=sum(counts.values()),
                compared_objects=len(pairs), fields=dict(sorted(counts.items())), samples=samples)
