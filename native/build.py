"""Compatibility entry point for scripts that invoke the native build via Python."""
from pathlib import Path
import subprocess
import sys


if __name__ == '__main__':
    script = Path(__file__).with_name('build.sh').resolve()
    sys.exit(subprocess.call(['sh', str(script), *sys.argv[1:]]))
