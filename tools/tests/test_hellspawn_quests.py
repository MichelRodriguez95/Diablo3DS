#!/usr/bin/env python3
"""Checks that the Hellspawn quest code agrees with its maps and data files."""
import re
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CODE = (ROOT / 'Source/hellspawn_quests.cpp').read_text()
ASSETS = ROOT / 'assets'


def read_map(name):
    data = (ASSETS / 'levels/hellspawn' / name).read_bytes()
    values = struct.unpack(f'<{len(data) // 2}H', data)
    width, height = values[:2]
    cells = 4 * width * height
    layers = [values[2 + width * height + i * cells:2 + width * height + (i + 1) * cells] for i in range(3)]
    return width, height, layers


def point(name):
    match = re.search(rf'Point {name} \{{ (\d+), (\d+) \}}', CODE)
    return int(match[1]), int(match[2])


width, height, (marks, monsters, objects) = read_map('forest.dun')
found = {mark: (16 + i % (2 * width), 16 + i // (2 * width)) for i, mark in enumerate(marks) if mark in (1, 4, 5)}
assert found == {1: point('ForestStart'), 4: point('ForestLight'), 5: point('ForestExit')}, found
assert any(monsters), 'the forest must have monsters'

speeches = {line.split('\t')[0] for line in (ASSETS / 'txtdata/text/textdat.tsv').read_text().splitlines()}
used = set(re.findall(r'"(NDS_\w+)"', CODE))
assert len(used) == 14 and used <= speeches, used - speeches

uniques = [line.split('\t') for line in (ASSETS / 'txtdata/monsters/unique_monstdat.tsv').read_text().splitlines()]
andariel = [row for row in uniques if row[1] == 'Andariel']
assert len(andariel) == 1 and andariel[0][0] == 'MT_SUCCUBUS' and uniques[-1] == andariel[0]

# Wirt used to stand on the bridge that leads to the forest.
for towners in [ASSETS / 'txtdata/towners/towners.tsv', ROOT / 'mods/hf/txtdata/towners/towners.tsv']:
    row = next(line.split('\t') for line in towners.read_text().splitlines() if line.startswith('TOWN_PEGBOY'))
    assert not (int(row[2]) <= 12 and 49 <= int(row[3]) <= 54)

listed = (ROOT / 'CMake/Assets.cmake').read_text()
for name in ['forest.dun', 'butcher.dun']:
    assert f'levels/hellspawn/{name}' in listed

po = (ROOT / 'Translations/es.po').read_text()
for text in re.findall(r'_\("([^"]+)"\)', CODE) + ["Butcher's Lair", 'Forest', 'Entrance to the Forest', 'Back to Town', 'Forest Lights']:
    assert f'msgid "{text}"\n' in po, text
print('PASS: forest marks, 14 speeches, Andariel, Wirt, packaged maps and Spanish texts')
