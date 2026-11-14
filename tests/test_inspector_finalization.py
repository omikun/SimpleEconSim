import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from client.web.finalize_economic_recording import finalize
from client.web.verify_economic_recording import object_stream


class InspectorFinalizationTests(unittest.TestCase):
    def test_stream_hash_matches_canonical_digest_bytes(self):
        graph = dict(root={'$ref': 1}, objects=[dict(id=1, cash=1.25, name='é'), dict(id=2, cash=0.0)])
        expected = hashlib.sha256(json.dumps(graph, sort_keys=True, separators=(',', ':'), allow_nan=False).encode()).hexdigest()
        with tempfile.TemporaryDirectory() as tmp:
            source, target = Path(tmp)/'state.json', Path(tmp)/'objects.jsonl'
            source.write_text(json.dumps(dict(graph=graph)))
            actual, root = object_stream(source, target)
            self.assertEqual(actual, expected)
            self.assertEqual(root, graph['root'])
            self.assertEqual([json.loads(line) for line in target.read_text().splitlines()], graph['objects'])

    def test_normalized_proof_is_bound_to_source_hashes_and_turn_coverage(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp); (root/'run').mkdir(); (root/'run-control').mkdir()
            metadata = dict(seed=1, mode='active', nation='A', currency='USD', source_signature='source',
                initial_fingerprint='initial', flags={}, settings={}, hash_seed='0', source_unchanged=True,
                final_state_signature='record', gameplay_rng='rng')
            (root/'run/overview.json').write_text(json.dumps(dict(metadata=metadata, turns=[dict(turn=1)], companies=[])))
            (root/'run-control/control.json').write_text(json.dumps(dict(metadata=dict(metadata, final_state_signature='control'), step_seconds=[1])))
            proof = dict(comparison_kind='direct_graph_pair', source_signature='source', original_record_hash='record',
                original_control_hash='control', graph_roots_equal=True, gameplay_rng_matches=True, turns=1,
                graph_comparison=dict(equal=True, normalized_treaty_identities=2))
            filename = root/'proof.json'; filename.write_text(json.dumps(proof))
            result = finalize(root, 'run', filename)['validation']
            self.assertTrue(result['state_matches']); self.assertFalse(result['raw_state_hashes_match'])
            self.assertIn('2 declared treaty', result['state_match_basis'])
            for key, value in [('source_signature', 'other'), ('original_record_hash', 'other'),
                               ('original_control_hash', 'other'), ('turns', 2), ('graph_roots_equal', False)]:
                with self.subTest(key=key):
                    filename.write_text(json.dumps(dict(proof, **{key: value})))
                    with self.assertRaises(ValueError):
                        finalize(root, 'run', filename)


if __name__ == '__main__':
    unittest.main()
