"""Build optional read acceleration: python setup_native.py build_ext --inplace."""
from setuptools import Extension, setup
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent / 'core'))
from native_acceleration import source_signature

setup(name='coc-native-reads', version='1.0',
      ext_modules=[Extension('core._native_reads', ['core/_native_reads.c'],
          define_macros=[('COC_NATIVE_SOURCE_SHA', '"' + source_signature() + '"')])])
