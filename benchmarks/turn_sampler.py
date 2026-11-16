"""Low-overhead, main-thread wall-stack samples for isolated turn benchmarks."""
from collections import Counter
from contextlib import contextmanager
import signal


class TurnSampler:
    def __init__(self, interval=.001):
        self.interval = interval
        self.leaf = Counter()
        self.inclusive = Counter()
        self.samples = 0
        self.paths = Counter()

    def _sample(self, number, frame):
        self.samples += 1
        first = True
        path = []
        while frame is not None:
            code = frame.f_code
            key = code.co_filename, frame.f_lineno, code.co_name
            if first:
                self.leaf[key] += 1
                first = False
            self.inclusive[key] += 1
            path.append(key)
            frame = frame.f_back
        self.paths[tuple(path)] += 1

    @contextmanager
    def record(self):
        handler = signal.getsignal(signal.SIGALRM)
        timer = signal.getitimer(signal.ITIMER_REAL)
        if timer != (0.0, 0.0):
            raise RuntimeError('Another real-time sampling timer is already active')
        signal.signal(signal.SIGALRM, self._sample)
        try:
            signal.setitimer(signal.ITIMER_REAL, self.interval, self.interval)
            yield
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
            signal.signal(signal.SIGALRM, handler)

    def report(self):
        def rows(counter):
            return [dict(file=file, line=line, function=function, samples=count,
                         fraction=count / max(1, self.samples))
                    for (file, line, function), count in counter.most_common(80)]
        return dict(samples=self.samples, interval=self.interval,
                    leaf=rows(self.leaf), inclusive=rows(self.inclusive),
                    paths=[dict(frames=path, samples=count, fraction=count / max(1, self.samples))
                           for path, count in self.paths.most_common(40)],
                    note='Wall-stack samples include native calls at their Python call sites; inclusive rows overlap.')
