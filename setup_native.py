"""Build optional read acceleration: python setup_native.py build_ext --inplace."""
from setuptools import Extension, setup
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent / 'core'))
from native_acceleration import source_signature, kernel_source_signature

setup(name='coc-native-reads', version='1.0',
      ext_modules=[Extension('core._native_reads', ['core/_native_reads.c'],
          define_macros=[('COC_NATIVE_SOURCE_SHA', '"' + source_signature() + '"')]),
          Extension('core._native_kernels', sorted(str(p) for p in Path('core/native_kernels').glob('*.cpp')),
                    depends=sorted(str(p) for p in Path('core/native_kernels').glob('*.hpp')), language='c++',
                    extra_compile_args=['-std=c++17', '-fno-fast-math', '-ffp-contract=off'],
                    define_macros=[('COC_KERNEL_SOURCE_SHA', '"' + kernel_source_signature() + '"')])])
