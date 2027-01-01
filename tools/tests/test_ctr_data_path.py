#!/usr/bin/env python3
"""Check that data, settings and saves all use the one shared 3DS folder."""
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
selector=(ROOT/'Source/platform/ctr/data_path.hpp').read_text()
assert 'return "sdmc:/3ds/devilutionx/";' in selector
# Both SDL entry points share it, and neither config path probes cwd on 3DS.
back=(ROOT/'Source/utils/sdl2_to_1_2_backports.cpp').read_text()
assert back.count('SDL_strdup(devilution::CtrDataPath())')==2
paths=(ROOT/'Source/utils/paths.cpp').read_text()
assert paths.count('#if !defined(__amigaos__) && !defined(__DJGPP__) && !defined(__3DS__)')==2
print('PASS: one fixed folder for all data/config/save paths')
