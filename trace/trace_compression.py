"""Bounded parallel compression of immutable trace frames, in submission order."""
from collections import deque
from concurrent.futures import Future, ThreadPoolExecutor
from threading import get_ident
import zlib

_executors = set()


def compress(encoded, level, _keepalive=None):
    compressor = zlib.compressobj(level, zlib.DEFLATED, -15)
    return compressor.compress(encoded) + compressor.flush(zlib.Z_SYNC_FLUSH)


def _worker_started(identity):
    identity.append(get_ident())


class FrameCompression:
    def __init__(self):
        self.worker = []
        self.executor = ThreadPoolExecutor(max_workers=1, thread_name_prefix='causal-compression',
                                          initializer=_worker_started, initargs=(self.worker,))
        # GC clears weakrefs before finalizers. Keep the executor alive until
        # writer.close(), so its worker cannot disappear before the final flush.
        _executors.add(self.executor)
        self.pending = deque()
        self.closed = False

    def submit(self, encoded, level, owner):
        try:
            if get_ident() in self.worker:
                # Last task references can finalize a writer on this worker.
                # Its remaining frames must not wait on the same worker.
                future = Future()
                future.set_result(compress(encoded, level))
            else:
                future = self.executor.submit(compress, encoded, level, owner)
        except RuntimeError:
            # Interpreter shutdown retires executors before object finalizers.
            # Finish those last immutable frames synchronously, without loss.
            future = Future()
            future.set_result(compress(encoded, level))
        self.pending.append(future)
        # At most four bounded payloads; backpressure includes compression time.
        return self.pending.popleft().result() if len(self.pending) >= 4 else None

    def drain(self):
        while self.pending:
            yield self.pending.popleft().result()

    def close(self):
        if not self.closed:
            self.closed = True
            _executors.discard(self.executor)
            self.executor.shutdown(wait=get_ident() not in self.worker, cancel_futures=True)
