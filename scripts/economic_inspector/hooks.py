"""Reversible observer hooks, including existing import aliases."""
import functools
import sys
import time
from pathlib import Path


class Hooks:
    def __init__(self):
        self.changes = []
        self.observer_seconds = 0.0
        self.phases = {}

    def replace(self, owner, name, replacement):
        self.changes.append((owner, name, getattr(owner, name)))
        setattr(owner, name, replacement)

    def aliases(self, original, replacement):
        root = Path(__file__).resolve().parents[2]
        for module in tuple(sys.modules.values()):
            filename = getattr(module, '__file__', None)
            if module is sys.modules[__name__] or not filename or not Path(filename).resolve().is_relative_to(root):
                continue
            for name, value in tuple(vars(module).items()):
                if value is original:
                    self.replace(module, name, replacement)

    def after(self, callback):
        started = time.perf_counter()
        try:
            return callback()
        finally:
            self.observer_seconds += time.perf_counter() - started

    def timed(self, owner, name, label):
        original = getattr(owner, name)
        @functools.wraps(original)
        def wrapper(*args, **kwargs):
            started = time.perf_counter()
            try:
                return original(*args, **kwargs)
            finally:
                self.phases[label] = self.phases.get(label, 0) + time.perf_counter() - started
        self.replace(owner, name, wrapper)

    def close(self):
        for owner, name, original in reversed(self.changes):
            setattr(owner, name, original)
        self.changes.clear()
