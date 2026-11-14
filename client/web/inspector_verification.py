"""Strict streaming comparison, normalizing only declared opaque treaty IDs.

Input object streams are `jq -c '.graph.objects[]'` of canonical state dumps.
No numeric value, object reference, order, status or policy field is dropped.
"""
import hashlib
import itertools
import json
from pathlib import Path
import re


def treaty_identities(objects):
    result, keys = {}, {}
    with Path(objects).open() as stream:
        for line in stream:
            if 'diplomacy.Treaty' not in line:
                continue
            row=json.loads(line)
            if not row.get('type','').endswith('.Treaty'):
                continue
            fields=row['fields'];identity=fields['treaty_id']
            key=tuple(fields[k] for k in ('nation_a','nation_b','treaty_type','signed_turn'))
            if key in keys and keys[key]!=identity:
                raise ValueError('Ambiguous duplicate treaty identity')
            keys[key]=identity
            result[identity]='treaty:'+json.dumps(key,separators=(',',':'))
    return result


def compare_object_streams(left, right):
    maps=[treaty_identities(p) for p in (left,right)]
    if set(maps[0].values())!=set(maps[1].values()):
        raise ValueError('Treaty identities describe different treaties')
    def normalizer(mapping):
        pattern=re.compile(r'(?<![A-Za-z0-9_])(?:'+'|'.join(re.escape(s) for s in sorted(mapping,key=len,reverse=True))+r')(?![A-Za-z0-9_])') if mapping else None
        # JSON-escape replacement text: treaty attributes include strings.
        return lambda text:pattern.sub(lambda m:json.dumps(mapping[m[0]])[1:-1],text) if pattern else text
    normal=[normalizer(m) for m in maps];hashes=[hashlib.sha256(),hashlib.sha256()]
    total=raw_differences=0
    with Path(left).open() as a,Path(right).open() as b:
        for index,(x,y) in enumerate(itertools.zip_longest(a,b)):
            if x is None or y is None:raise ValueError('Object count differs')
            total+=1;raw_differences+=x!=y
            xx,yy=normal[0](x),normal[1](y)
            if xx!=yy:raise ValueError(f'Non-identity state difference at object {index}')
            hashes[0].update(xx.encode());hashes[1].update(yy.encode())
    return dict(objects=total,raw_differing_objects=raw_differences,
        normalized_treaty_identities=len(maps[0]),normalized_object_stream_sha256=hashes[0].hexdigest(),
        equal=hashes[0].digest()==hashes[1].digest(),identity_maps=maps,
        rule='Only Treaty.treaty_id and exact references to its declared identity are renamed; every other byte in the canonical object stream remains compared')


def compare_recorded_data(original, repeat):
    original,repeat=Path(original),Path(repeat)
    a=json.loads((original/'overview.json').read_text());b=json.loads((repeat/'overview.json').read_text())
    for key in ('seed','nation','currency','mode','source_signature','initial_fingerprint','flags','settings','hash_seed','gameplay_rng'):
        if a['metadata'][key]!=b['metadata'][key]:raise ValueError('Repeat differs: '+key)
    if a['initial']!=b['initial']:raise ValueError('Initial census differs')
    if len(a['turns'])!=len(b['turns']):raise ValueError('Turn count differs')
    for x,y in zip(a['turns'],b['turns']):
        if {k:v for k,v in x.items() if k!='timing'}!={k:v for k,v in y.items() if k!='timing'}:
            raise ValueError('Recorded economic data differs at turn '+str(x['turn']))
    names={p.name for p in (original/'companies').glob('*.json')}
    if names!={p.name for p in (repeat/'companies').glob('*.json')}:raise ValueError('Company coverage differs')
    for name in names:
        if json.loads((original/'companies'/name).read_text())!=json.loads((repeat/'companies'/name).read_text()):
            raise ValueError('Company history differs: '+name)
    return dict(turns=len(a['turns']),companies=len(names),equal=True,
                note='Every recorded non-timing turn field and complete company history matches exactly; isolated timings remain separate')
