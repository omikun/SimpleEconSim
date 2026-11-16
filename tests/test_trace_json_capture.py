"""Immutable capture remains lossless across mixed packets and old prefixes."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from trace_codec import CompactTraceWriter, iter_records, _frames
from trace_json_capture import EncodedEvent, encoded_payload, unpack_json
from trace_packing import canonical, SharedEvidence, SharedInputs


class JsonCaptureTests(unittest.TestCase):
    def test_subject_keys_keep_stdlib_spacing_escaping_and_float_format(self):
        from trace_json_capture import subject_json
        for subject in ({'type': 'tile', 'id': 'مصر\x7f', 'buyer_id': 1, 'good': 'food'},
                        {'active': True, 'empty': None, 'number': 10**40},
                        {'x': 1e-7, 'y': -0.0}, {'nested': {'x': 1}},
                        {'surrogate': '\ud800'}, {1: 'integer key'}):
            self.assertEqual(subject_json(subject), json.dumps(subject, sort_keys=True))

    def test_native_and_fallback_preserve_finite_float_bits_and_reject_objects(self):
        import math
        import random
        import struct
        from datetime import datetime
        from decimal import Decimal
        from uuid import UUID
        import trace_json_capture as capture
        rng = random.Random(428)
        values = [struct.unpack('>d', rng.getrandbits(64).to_bytes(8))[0]
                  for _ in range(10000)]
        values = [x for x in values if math.isfinite(x)] + [-0.0, 0.0]
        for encoder in (capture._encode, None):
            with patch.object(capture, '_encode', encoder):
                actual = json.loads(capture.capture_json({'values': values}))['values']
                self.assertEqual([struct.pack('>d', x) for x in actual],
                                 [struct.pack('>d', x) for x in values])
                for bad in (float('nan'), float('inf'), -float('inf')):
                    with self.assertRaises(ValueError): capture.capture_json({'x': bad})
                for bad in (Decimal('1.2'), datetime(2020, 1, 1), UUID(int=0), {1}, b'x'):
                    with self.assertRaises(TypeError): capture.capture_json({'x': bad})

    def test_embedded_json_preserves_scalar_types_and_strict_validation(self):
        rows = [{'inputs': {'text': 'مصر "\\\n', 'values': [0, 0.0, -0.0, True, None, 10**40]}}]
        captured = [EncodedEvent.capture(row) for row in rows]
        actual = encoded_payload(captured, '0'*64, 7)
        expected = dict(count_before=7, previous_digest='0'*64,
                        packet=dict(version=3, covered_observations=0, rows=rows))
        self.assertEqual(canonical(json.loads(actual)), canonical(expected))
        self.assertEqual(canonical(unpack_json(json.loads(actual)['packet'])), canonical(rows))
        with self.assertRaises(ValueError): EncodedEvent.capture({'value': float('nan')})
        with self.assertRaises(TypeError): EncodedEvent.capture({'value': {1, 2}})

    def test_mixed_shared_evidence_and_mutable_inputs_match_column_capture(self):
        with tempfile.TemporaryDirectory() as temporary:
            views = []
            for mode in ('columns', 'json'):
                path = Path(temporary)/(mode+'.ctr')
                writer = CompactTraceWriter(path, capture_mode=mode)
                evidence = SharedEvidence({'people': [{'id': 1, 'cash': 7}]})
                expected = []
                try:
                    for i in range(150):
                        inputs = SharedInputs(evidence, {'i': i}) if i % 31 == 0 else {'values': [i]}
                        row = dict(run_id='same', branch_id='main', sequence=i, event_id=f'same:{i}',
                                   kind='fixture', inputs=inputs, **{'@rule': 'literal'})
                        expected.append(json.loads(canonical(row)))
                        writer.append(row)
                        if i % 31:
                            inputs['values'].append(999)
                finally:
                    writer.close()
                actual = [json.loads(record.payload) for record in iter_records(path)]
                self.assertEqual(actual, expected)
                views.append(actual)
                if mode == 'json':
                    versions = {json.loads(payload)['packet']['version']
                                for _, kind, payload, *_ in _frames(path) if kind == b'P'}
                    self.assertEqual(versions, {2, 3})
            self.assertEqual(*views)

    def test_resume_old_column_prefix_without_rewriting_it(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)/'resume.ctr'
            writer = CompactTraceWriter(path, capture_mode='columns')
            writer.append({'kind': 'first'}); writer.close()
            prefix = path.read_bytes()
            writer = CompactTraceWriter(path, resume=True)
            writer.append({'kind': 'second'}); writer.close()
            self.assertTrue(path.read_bytes().startswith(prefix))
            self.assertEqual([r.row['kind'] for r in iter_records(path)], ['first', 'second'])

    def test_malformed_or_unbounded_packets_are_rejected(self):
        for packet in ({'version': 3, 'rows': [], 'covered_observations': 0},
                       {'version': 3, 'rows': [{}]*1025, 'covered_observations': 0},
                       {'version': 3, 'rows': [1], 'covered_observations': 0},
                       {'version': 3, 'rows': [{}], 'covered_observations': True}):
            with self.subTest(packet=packet):
                with self.assertRaises(ValueError): unpack_json(packet)


if __name__ == '__main__':
    unittest.main()
