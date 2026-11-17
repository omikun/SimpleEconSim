"""Build the standalone importer without linking Python or its runtime."""
import argparse
import ast
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=Path('tmp/native-game'))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    args.output.mkdir(parents=True, exist_ok=True)
    tree = ast.parse((root / 'core/world_config.py').read_text())
    flags = next(node for node in tree.body if isinstance(node, ast.ClassDef)
                 and node.name == 'GameplayFlags')
    names = [node.target.id for node in flags.body if isinstance(node, ast.AnnAssign)]
    version = next(ast.literal_eval(node.value) for node in tree.body
                   if isinstance(node, ast.Assign) and any(
                       isinstance(target, ast.Name) and target.id == 'GAMEPLAY_FLAGS_VERSION'
                       for target in node.targets))
    loan_payments = next(ast.literal_eval(node.value) for node in tree.body
                         if isinstance(node, ast.Assign) and any(
                             isinstance(target, ast.Name) and target.id == 'BANK_LOAN_PAYMENTS'
                             for target in node.targets))
    max_loss_turns = next(ast.literal_eval(node.value) for node in tree.body
                          if isinstance(node, ast.Assign) and any(
                              isinstance(target, ast.Name) and target.id == 'MAX_UNPROFITABLE_BORROW_TURNS'
                              for target in node.targets))
    profitability_lookback = next(ast.literal_eval(node.value) for node in tree.body
                                  if isinstance(node, ast.Assign) and any(
                                      isinstance(target, ast.Name) and target.id == 'PROFITABILITY_LOOKBACK_TURNS'
                                      for target in node.targets))
    header = '#pragma once\n#include <array>\n#include <string_view>\nnamespace coc {\n'
    header += f'constexpr unsigned gameplay_version = {version};\n'
    header += f'constexpr unsigned bank_loan_payments = {loan_payments};\n'
    header += f'constexpr unsigned max_unprofitable_borrow_turns = {max_loss_turns};\n'
    header += f'constexpr unsigned profitability_lookback_turns = {profitability_lookback};\n'
    header += f'constexpr std::array<std::string_view, {len(names)}> gameplay_names = {{\n'
    header += ',\n'.join(f'    "{name}"' for name in names) + '\n};\n}\n'
    (args.output / 'gameplay_schema.hpp').write_text(header)
    flags = ['clang++', '-std=c++17', '-O3', '-Wall', '-Wextra', '-Werror',
             '-fno-fast-math', '-ffp-contract=off', '-I', str(args.output), '-I', str(root / 'core/native_kernels')]
    objects = []
    sources = sorted(path for path in (root / 'native/src').glob('*.cpp') if path.stem != 'main')
    for source in sources:
        name = source.stem
        target = args.output / (name + '.o')
        subprocess.run([*flags, '-c', str(source),
                        '-o', str(target)], check=True)
        objects.append(target)
    library = args.output / 'libcoc-world.a'
    with tempfile.TemporaryDirectory(dir=args.output) as directory:
        fresh = Path(directory) / 'libcoc-world.a'
        subprocess.run(['ar', 'rcs', str(fresh), *(str(path) for path in objects)], check=True)
        fresh.replace(library)
    libraries = ['-lz'] + ([] if sys.platform == 'darwin' else ['-lcrypto'])
    subprocess.run([*flags, str(root / 'native/src/main.cpp'), str(library), *libraries,
                    '-o', str(args.output / 'coc-native')], check=True)


if __name__ == '__main__':
    main()
