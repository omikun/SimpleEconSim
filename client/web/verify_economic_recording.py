"""Compare saved full states against run hashes, then normalize only treaty IDs."""
import argparse
import gc
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

from client.web.inspector_verification import compare_object_streams


def compare_gameplay_sources(left, right):
    paths = ['agents', 'core', 'economy', 'macro', 'meso', 'micro', 'scenarios', 'terrain', 'sim_server', 'sitecustomize.py']
    manifests = [subprocess.check_output(['git', 'ls-tree', '-r', rev, '--', *paths]) for rev in (left, right)]
    if not manifests[0] or manifests[0] != manifests[1]:
        raise ValueError('Gameplay source trees differ')
    if subprocess.check_output(['git', 'diff', '--name-only', right, '--', *paths]).strip():
        raise ValueError('Gameplay working tree differs from recorded revision')
    return dict(equal=True, paths=paths, revisions=[left, right],
                git_tree_manifest_sha256=hashlib.sha256(manifests[0]).hexdigest())


def object_stream(source, destination):
    """Use the same canonical JSON as state_digest, with fast per-object chunks."""
    state = json.loads(Path(source).read_text())
    graph = state['graph']
    if set(graph) != {'root', 'objects'}:
        raise ValueError('Unsupported canonical graph')
    encode = lambda value: json.dumps(value, sort_keys=True, separators=(',', ':'), allow_nan=False)
    digest = hashlib.sha256(b'{"objects":[')
    with Path(destination).open('w') as stream:
        for index, row in enumerate(graph['objects']):
            text = encode(row)
            if index:
                digest.update(b',')
            digest.update(text.encode())
            stream.write(text+'\n')
    digest.update(b'],"root":'+encode(graph['root']).encode()+b'}')
    return digest.hexdigest(), graph['root']


def verify(root, run, record_state, control_state):
    root = Path(root)
    overview = json.loads((root/run/'overview.json').read_text())
    control = json.loads((root/(run+'-control')/'control.json').read_text())
    a, b = overview['metadata'], control['metadata']
    for key in ('initial_fingerprint', 'seed', 'hash_seed', 'nation', 'mode', 'flags', 'settings'):
        if a[key] != b[key]:
            raise ValueError('Unpaired run: '+key)
    sources = compare_gameplay_sources(b['git_head'], a['git_head'])
    if a['gameplay_rng'] != b['gameplay_rng']:
        raise ValueError('Gameplay RNG differs')
    if len(overview['turns']) != len(control['step_seconds']):
        raise ValueError('Turn coverage differs')
    with tempfile.TemporaryDirectory(prefix='inspector-objects-') as tmp:
        paths = [Path(tmp)/name for name in ('record.jsonl', 'control.jsonl')]
        results = []
        for source, destination in zip((record_state, control_state), paths):
            results.append(object_stream(source, destination))
            gc.collect()
        for (actual, _), meta in zip(results, (a, b)):
            if actual != meta['final_state_signature']:
                raise ValueError('State file does not match recorded hash')
        if results[0][1] != results[1][1]:
            raise ValueError('Graph roots differ')
        comparison = compare_object_streams(*paths)
    return dict(schema_version=2, comparison_kind='direct_graph_pair', turns=len(overview['turns']),
        source_signature=a['source_signature'], control_source_signature=b['source_signature'],
        gameplay_source_comparison=sources, original_record_hash=results[0][0],
        original_control_hash=results[1][0], graph_roots_equal=True, gameplay_rng_matches=True,
        graph_comparison=comparison,
        notes=['Full graphs are hashed against their run metadata before comparison.',
               'Only declared opaque treaty IDs and exact references are consistently renamed.',
               'Diagnostic export and comparison time is outside measured simulation turns.'])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--recordings', type=Path, required=True)
    p.add_argument('--run', required=True)
    p.add_argument('--record-state', type=Path, required=True)
    p.add_argument('--control-state', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    proof = verify(args.recordings, args.run, args.record_state, args.control_state)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(proof, indent=2)+'\n')
    print(f"Verified {proof['turns']} turns / {proof['graph_comparison']['objects']:,} canonical objects")


if __name__ == '__main__':
    main()
