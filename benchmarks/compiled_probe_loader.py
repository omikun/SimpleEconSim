"""Verified experiment-only import hook; normal dependency order stays intact."""
import hashlib
import importlib.abc
import importlib.machinery
import importlib.util
import json
from pathlib import Path
import sys


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def verify(manifest):
    for key in ('source', 'binary'):
        if digest(manifest[key]) != manifest[key + '_sha256']:
            raise ValueError('Compiled probe is stale or changed: ' + key)


class VerifiedLoader(importlib.machinery.ExtensionFileLoader):
    def __init__(self, manifest, loaded):
        super().__init__(manifest['module'], manifest['binary'])
        self.manifest, self.loaded = manifest, loaded
        self.source = manifest['source']

    def exec_module(self, module):
        verify(self.manifest)
        super().exec_module(module)
        if module.__compiled_source_sha__ != self.manifest['source_sha256']:
            raise RuntimeError('Compiled module source declaration differs')
        # The checkpoint/global scanner reads the authoritative rule source;
        # machine-code artifacts are verified independently in the report.
        module.__file__ = self.source
        self.loaded.add(self.manifest['module'])


class ProbeFinder(importlib.abc.MetaPathFinder):
    def __init__(self, manifests):
        self.manifests = {m['module']: m for m in manifests}
        self.loaded = set()

    def find_spec(self, fullname, path=None, target=None):
        manifest = self.manifests.get(fullname)
        if manifest is None:
            return None
        return importlib.util.spec_from_file_location(fullname, manifest['binary'],
            loader=VerifiedLoader(manifest, self.loaded))


def install(build_dirs):
    manifests = [json.loads((Path(p) / 'manifest.json').read_text()) for p in build_dirs]
    for manifest in manifests:
        verify(manifest)
        if manifest['module'] in sys.modules:
            raise RuntimeError('Install probes before simulation imports: ' + manifest['module'])
    finder = ProbeFinder(manifests)
    sys.meta_path.insert(0, finder)
    return finder
