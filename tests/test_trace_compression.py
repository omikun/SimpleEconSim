"""Compression may overlap computation; published boundaries remain complete."""
import json
from pathlib import Path
import tempfile
import threading
import subprocess
import sys
import unittest
from unittest.mock import patch

from run_trace import verify
from trace_codec import CompactTraceWriter, iter_records


class CompressionTests(unittest.TestCase):
    def test_last_task_can_finalize_writer_with_a_partial_next_packet(self):
        source = '''
import sys, threading
from pathlib import Path
import trace_compression
from trace_codec import CompactTraceWriter, iter_records
path = Path(sys.argv[1]) / 'last-task.ctr'
writer = CompactTraceWriter(path)
writer.append({'record_class': 'metadata'})
original = trace_compression.compress
started, release = threading.Event(), threading.Event()
def blocked(*args):
    started.set()
    assert release.wait(5)
    return original(*args)
trace_compression.compress = blocked
for sequence in range(1025):
    writer.append({'kind': 'fixture', 'sequence': sequence})
assert started.wait(5)
del writer
release.set()
for thread in threading.enumerate():
    if thread.name.startswith('causal-compression'):
        thread.join(5)
        assert not thread.is_alive()
assert len(list(iter_records(path))) == 1026
'''
        with tempfile.TemporaryDirectory() as directory:
            result = subprocess.run([sys.executable, '-c', source, directory],
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn('Exception ignored', result.stderr)

    def test_cyclic_writer_cleanup_and_interpreter_shutdown_finish_pending_frames(self):
        source = '''
import gc, sys
from pathlib import Path
from trace_codec import CompactTraceWriter, iter_records
root = Path(sys.argv[1])
for i in range(30):
    writer = CompactTraceWriter(root / (str(i) + '.ctr'))
    writer.cycle = writer
    writer.append({'record_class': 'metadata'})
    writer.append({'kind': 'pending'})
    del writer
    gc.collect()
    assert len(list(iter_records(root / (str(i) + '.ctr')))) == 2
writer = CompactTraceWriter(root / 'shutdown.ctr')
writer.append({'record_class': 'metadata'})
writer.append({'kind': 'pending'})
'''
        with tempfile.TemporaryDirectory() as directory:
            result = subprocess.run([sys.executable, '-c', source, directory],
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn('Exception ignored', result.stderr)
            self.assertEqual(len(list(iter_records(Path(directory) / 'shutdown.ctr'))), 2)

    def test_parallel_frames_are_byte_identical_and_checkpoint_waits(self):
        with tempfile.TemporaryDirectory() as directory:
            paths = []
            for parallel in (False, True):
                path = Path(directory) / f'{parallel}.ctr'
                writer = CompactTraceWriter(path, parallel_compression=parallel)
                try:
                    writer.append({'record_class': 'metadata', 'run_id': 'same'})
                    for sequence in range(1, 600):
                        writer.append({'kind': 'fixture', 'sequence': sequence,
                                       'inputs': {'numbers': [sequence, -0.0, 1e-100]}})
                    writer.flush_pending()
                    writer.append({'kind': 'turn_checkpoint', 'sequence': 600,
                                   'count_before': 600, 'event_count_before': 600,
                                   'sha256_before': writer.digest,
                                   'digest_scope': writer.digest_scope})
                    if parallel:
                        self.assertFalse(writer._compression.pending)
                    self.assertEqual(path.stat().st_size, writer.end_offset)
                    self.assertEqual(verify(path)['checkpoints'], 1)
                finally:
                    writer.close()
                paths.append(path)
            self.assertEqual(paths[0].read_bytes(), paths[1].read_bytes())

    def test_compression_error_preserves_prefix_and_workers_close(self):
        before = {t.ident for t in threading.enumerate()}
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'failed.ctr'
            writer = CompactTraceWriter(path)
            writer.append({'record_class': 'metadata', 'run_id': 'same'})
            boundary = writer.end_offset
            try:
                with patch('trace_compression.compress', side_effect=OSError('compression failed')):
                    writer.append({'kind': 'ordinary'})
                    with self.assertRaisesRegex(OSError, 'compression failed'):
                        writer.publish()
                self.assertEqual(writer.end_offset, boundary)
                self.assertEqual([r.row['record_class'] for r in iter_records(path)], ['metadata'])
                with self.assertRaises(OSError): writer.append({'kind': 'later'})
            finally:
                writer.close()
        self.assertTrue({t.ident for t in threading.enumerate()} <= before)


if __name__ == '__main__':
    unittest.main()
