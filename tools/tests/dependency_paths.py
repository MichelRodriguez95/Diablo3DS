"""Locates the third-party sources that some tests read.

An explicit path in argv[1] wins. Otherwise use the folder in
DEVILUTIONX_TEST_SOURCES, which defaults to ../deps-3ds/test-sources.
"""
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCES = Path(os.environ.get('DEVILUTIONX_TEST_SOURCES', ROOT.parent / 'deps-3ds' / 'test-sources'))


def dependency(name):
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else SOURCES / name
    if not path.exists():
        sys.exit(f'{path} not found: pass the path of {name} as the first argument or set DEVILUTIONX_TEST_SOURCES')
    return path
