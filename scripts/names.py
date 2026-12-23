#!/usr/bin/env python3
"""Make src/names.txt, the games' names by serial, from Redump's list of PlayStation discs.

usage: scripts/names.py DAT    the .dat (or its .zip) of https://redump.info/datfile/psx/serial,version

Redump calls its lists "publicly available information to be used however people see fit"
(https://wiki.redump.info/Redump). Only serials and names are taken.

A line is SERIAL, disc number, how many discs the set has, the serial of the set's first disc, name; with tabs between.
"""
import re
import sys
import zipfile
from pathlib import Path
from xml.etree import ElementTree


def read(path):
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            return z.read(z.infolist()[0])
    return Path(path).read_bytes()


def serials(text):
    for part in (text or '').split(','):
        m = re.match(r'\s*([A-Z]{4})[- ]?(\d{5})(?!\d)', part.upper())
        if m:
            yield f'{m[1]}-{m[2]}'


KEEP = re.compile(r'\((Version \d+|Demo|Trial|Beta|Taikenban[^)]*)\)')
ARTICLE = re.compile(r"^(.+?), (The|A|An|Le|La|Les|Der|Die|Das|El|Los|Las|Il|I)(?=$|: | - | \()")


def tidy(name):
    """The name as a player knows it: no region, languages or edition, and its article in front."""
    kept = ''.join(' ' + m[0] for m in KEEP.finditer(name))
    name = re.sub(r'\s*\([^()]*\)', '', name).strip()
    m = ARTICLE.match(name)
    if m:
        name = f'{m[2]} {m[1]}{name[m.end():]}'
    return name + kept


games = []
for game in ElementTree.fromstring(read(sys.argv[1])).iter('game'):
    full = game.get('name')
    disc = re.search(r' \(Disc (\d+)\)', full)
    games.append({
        'serials': list(dict.fromkeys(serials(game.findtext('serial')))),
        'set': full[:disc.start()] if disc else full,
        'disc': int(disc[1]) if disc else 0,
        'name': tidy(game.findtext('description') or full),
        # one serial can be of several discs: the plain release is the best name for all of them
        'order': (game.findtext('category') != 'Games', disc is None and '(Disc' in full, full.count('('), int(game.get('id') or 0)),
    })
games.sort(key=lambda g: g['order'])

sets = {}
for g in games:
    if g['disc'] and g['serials']:
        sets.setdefault(g['set'], {}).setdefault(g['disc'], g['serials'])

out = {}
for g in games:
    discs = sets.get(g['set'], {}) if g['disc'] else {}
    several = len(discs) > 1 and 1 in discs
    for s in g['serials']:
        # a set can have one serial for all of its discs, or list them all with each: this disc's is then unknown
        shared = several and sum(s in d for d in discs.values()) > 1
        first = discs[1][0] if several else s
        out.setdefault(s, (0 if shared or not several else g['disc'], max(discs) if several else 1, first, g['name']))

target = Path(__file__).resolve().parent.parent / 'src/names.txt'
target.write_text(''.join(f'{s}\t{d}\t{n}\t{f}\t{name}\n' for s, (d, n, f, name) in sorted(out.items())), encoding='utf-8')
print(f'{len(out)} serials -> {target}')
