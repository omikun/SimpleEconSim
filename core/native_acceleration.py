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


def kernel_source_signature():
    digest = hashlib.sha256()
    directory = Path(__file__).with_name('native_kernels')
    for path in sorted(directory.iterdir()):
        if path.suffix in ('.cpp', '.hpp'):
            digest.update(path.name.encode())
            digest.update(path.read_bytes())
    return digest.hexdigest()


@lru_cache(maxsize=1)
def kernels():
    try:
        module = importlib.import_module('_native_kernels')
    except ImportError:
        return None
    return module if getattr(module, 'SOURCE_SHA256', None) == kernel_source_signature() else None
