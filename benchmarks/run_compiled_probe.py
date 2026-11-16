"""Run the normal full-recording harness with one verified compiled phase."""
import argparse
import json
import os
from pathlib import Path
import sys
from benchmarks.compiled_probe_loader import install, verify


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, action='append', required=True)
    args, remaining = parser.parse_known_args()
    finder = install(args.build_dir)
    from benchmarks.profile_turn_budget import main as profile
    sys.argv = ['profile_turn_budget.py', *remaining]
    profile()
    for manifest in finder.manifests.values():
        verify(manifest)
    if not finder.loaded:
        raise RuntimeError('The run did not use any requested compiled modules')
    result_path = Path(remaining[remaining.index('--output') + 1]) / 'report.json'
    report = json.loads(result_path.read_text())
    report['compiled_probe'] = list(finder.manifests.values())
    report['compiled_modules_loaded'] = sorted(finder.loaded)
    report['compiled_probe_unchanged'] = True
    result_path.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    if os.environ.get('PYTHONHASHSEED') != '0':
        os.execve(sys.executable, [sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]],
                  {**os.environ, 'PYTHONHASHSEED': '0'})
    main()
