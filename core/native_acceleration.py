"""Load optional read kernels only when they match their checked-in source."""
from functools import lru_cache
import hashlib
import importlib
from pathlib import Path


def source_signature():
    return hashlib.sha256(Path(__file__).with_name('_native_reads.c').read_bytes()).hexdigest()


@lru_cache(maxsize=1)
def backend():
    try:
        module = importlib.import_module('_native_reads')
    except ImportError:
        return None
    return module if getattr(module, 'SOURCE_SHA256', None) == source_signature() else None
