"""Compile an unchanged Python phase into C++ for an isolated experiment.

Generated sources/binaries stay in tmp. No production import path is changed.
Type inference and annotation-based conversions are disabled: Python numeric
semantics remain the reference, alongside the explicit array kernels.
"""
import argparse
import importlib.util
import json
from pathlib import Path
import re
from benchmarks.compiled_probe_loader import digest


def main():
    from setuptools import Extension, setup
    import Cython
    from Cython.Build import cythonize
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--module', default='agriculture')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if not re.fullmatch(r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*', args.module):
        parser.error('Use a simulation module name')
    root = Path(__file__).resolve().parents[1]
    spec = importlib.util.find_spec(args.module)
    if spec is None or not spec.origin:
        parser.error('Module source was not found')
    source = Path(getattr(spec.loader, 'source', spec.origin)).resolve()
    if source.suffix != '.py' or not source.is_relative_to(root):
        parser.error('Only Python source from this checkout can be compiled')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    relative_module = args.module.replace('.', '/')
    copy = output / 'sources' / (relative_module + '.py')
    copy.parent.mkdir(parents=True, exist_ok=True)
    signature = digest(source)
    copy.write_bytes(source.read_bytes() +
                     ('\n__compiled_source_sha__ = ' + repr(signature) + '\n').encode())
    directives = dict(language_level=3, infer_types=False, annotation_typing=False,
                      binding=True, nonecheck=True, boundscheck=True, wraparound=True)
    flags = ['-std=c++17', '-fno-fast-math', '-ffp-contract=off']
    extension = Extension(args.module, [str(copy)], language='c++', extra_compile_args=flags)
    setup(name='coc-phase-probe', version='0', script_args=[
        'build_ext', '--build-lib', str(output), '--build-temp', str(output / 'objects')],
        ext_modules=cythonize([extension], compiler_directives=directives,
                             build_dir=str(output / 'generated')))
    from importlib.machinery import EXTENSION_SUFFIXES
    binary = next(output / (relative_module + suffix) for suffix in EXTENSION_SUFFIXES
                  if (output / (relative_module + suffix)).exists())
    manifest = dict(module=args.module, source=str(source), source_sha256=signature,
        binary=str(binary), binary_sha256=digest(binary), cython=Cython.__version__,
        directives=directives, compiler_flags=flags,
        note='Experimental whole-phase C++ generation; no production activation.')
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')


if __name__ == '__main__':
    main()
