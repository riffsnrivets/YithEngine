#!/usr/bin/env python3
"""Build the release zip of the example game and check what is in it.

    py -3 tools/paketle.py                  build zero.exe, write ciktilar/zero_ornek_<version>.zip, check it
    py -3 tools/paketle.py --denetle X.zip  only the checks

The zip runs in an empty folder, without Quake: zero.exe and its DLLs, "zbase" (base data: the part of
LibreQuake the game needs, no maps, demos or music) and the example game in the engine's default game folder.
Game files come from the repository (what git knows, nothing else), LibreQuake from ZERO_LIBREQUAKE (see kapi.py).
The gate builds the zip, checks it, and starts it from a throw-away folder. Same input, same bytes.
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import sys
import zipfile

import idscan

ROOT = Path(__file__).resolve().parent.parent
QUAKE = ROOT / 'Quake'
TOOLS = ROOT / 'tools'
EXAMPLE = ROOT / 'sdk/example_lua'
OUT = ROOT / 'ciktilar'
BASE = 'zbase'
# the exe's imports and theirs; libmpg123 and libmikmod are in the repository but not linked
DLLS = [ROOT / 'Windows/SDL2/lib64/SDL2.dll'] + [ROOT / 'Windows/codecs/x64' / (n + '.dll') for n in (
    'libFLAC-8', 'libmad-0', 'libogg-0', 'libopus-0', 'libopusfile-0', 'libvorbis-0', 'libvorbisfile-3', 'libxmp')]
# the example's enemies live next to their build scripts
ENEMIES = [TOOLS / 'iqm' / d / (n + e) for d, n in (('soldier', 'soldier'), ('', 'robot')) for e in ('.iqm', '.png', '.zsk')]
LQ_DOCS = ['COPYING', 'CREDITS', 'README-IMPORTANT-LICENCE-INFO', 'freedoom-docs/COPYING.adoc', 'freedoom-docs/CREDITS',
           'misc-docs/COPYING', 'misc-docs/LibreProgsDeluxe.md', 'misc-docs/pop.lmp.md']
# LibreQuake files the example never opens: its maps (not the item boxes b_*), demos, other engines' files
LQ_SKIP = re.compile(r'maps/(?!b_)|.*\.dem$|qwprogs\.dat$|default_(fte|darkplaces)\.cfg$')
# loose files next to its paks that its default.cfg executes or offers
LQ_LOOSE = ['style_ironwail_modern.cfg', 'style_ironwail_retro.cfg', 'zoom90.cfg', 'zoom120.cfg']

# PENDING DECISION (Emre, see DURUM.md): two LibreQuake files are byte for byte id's. Until it is made the
# checks let exactly these two contents pass, with a warning. Remove an entry here to make it an error again.
PENDING = {
    '6b20b5bc4ea965ef1852b05670d043ca16148a0ecad4e63028121c8aebc268fe': 'gfx/palette.lmp',
    '59a7a58a257ae6a231ca4201a8330fa9d90779ea5e230e07d530f2478521bb9a': 'gfx/pop.lmp',
}
# qzero/progs/*_lod1.mdl, *_lod2.mdl: simplified from id's models. By content: tools/idscan_turetilmis.txt
DERIVED_NAME = re.compile(r'(^|/)\w+_lod\d\.mdl$', re.I)
PISTOL_NAME = re.compile(r'(^|/)v_pistol\.\w+$', re.I)


def define(name):
    return re.search(r'^#define\s+%s\s+"([^"]+)"' % name, (QUAKE / 'zero.h').read_text('utf-8'), re.M).group(1)


def make_pak(files):
    body, table, pos = [], [], 12
    for name, data in sorted(files.items()):
        table.append(name.encode('latin1').ljust(56, b'\0') + struct.pack('<ii', pos, len(data)))
        body.append(data)
        pos += len(data)
    return b''.join([b'PACK', struct.pack('<ii', pos, 64 * len(table)), *body, *table])


def base_pak(librequake):
    files = {}
    for pak in ('pak0.pak', 'pak1.pak'):        # as in the engine, the later pak wins
        files.update(idscan.pak_entries((librequake / 'id1' / pak).read_bytes()))
    files = {n: d for n, d in files.items() if not LQ_SKIP.match(n)}
    files.update((n, (librequake / 'id1' / n).read_bytes()) for n in LQ_LOOSE)
    return make_pak(files)


def contents(exe, librequake):
    """{name in the zip: bytes}"""
    game = define('ZERO_DEFAULT_GAME')
    files = {'zero.exe': exe, 'LICENSE': ROOT / 'LICENSE.txt', 'THIRD_PARTY.md': ROOT / 'THIRD_PARTY.md',
             'OKUBENI.txt': TOOLS / 'paket/OKUBENI.txt'}
    files.update((p.name, p) for p in DLLS)
    files.update(('%s/docs/%s' % (BASE, d), librequake / 'id1/docs' / d) for d in LQ_DOCS)
    for p in map(Path, idscan.tracked_files(ROOT)):
        if p.is_relative_to(EXAMPLE) and p.is_file():
            files['%s/%s' % (game, p.relative_to(EXAMPLE).as_posix())] = p
    files.update(('%s/models/%s' % (game, p.name), p) for p in ENEMIES)
    files = {name: p.read_bytes() for name, p in files.items()}
    files[BASE + '/pak0.pak'] = base_pak(librequake)
    return files


def write_zip(path, files):
    path.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))     # a fixed date: same input, same zip
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, data)


def all_names(data, label=''):
    """(name, bytes) of every file in a zip, and of every file in the paks in it."""
    for name, sub in idscan.zip_entries(data):
        yield label + name, sub
        for inner, d in idscan.pak_entries(sub):
            yield label + name + ':' + inner, d


def check(path):
    """Return (problems, pending): what must not be in a release, and what waits for a decision."""
    data = Path(path).read_bytes()
    known = {}
    for name in idscan.LISTS:
        known.update(idscan.load_list(TOOLS / name))
    pending = {k: v for k, v in known.items() if k[1] in PENDING}
    hits, waiting = [], []
    idscan.scan_bytes(data, 'zip', {k: v for k, v in known.items() if k not in pending}, hits)
    idscan.scan_bytes(data, 'zip', pending, waiting)
    problems = ['%s = %s' % h for h in hits]
    for name, sub in all_names(data):
        own = EXAMPLE / 'models' / re.split('[/:]', name)[-1]
        if DERIVED_NAME.search(name):
            problems.append('%s: id modelinden türetilmiş adı' % name)
        if PISTOL_NAME.search(name) and (not own.is_file() or own.read_bytes() != sub):
            problems.append('%s: depodaki tabanca değil' % name)
    return problems, [w[0] for w in waiting]


def package(exe, librequake):
    """Build and check the zip; return (path, problems, pending)."""
    path = OUT / ('zero_ornek_%s.zip' % define('ZERO_ENGINE_VERSION'))
    write_zip(path, contents(exe, librequake))
    return (path, *check(path))


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description='Örnek oyunun dağıtım zip\'i')
    ap.add_argument('--denetle', metavar='ZIP', help='yalnız bu zip\'i denetle')
    args = ap.parse_args()
    if args.denetle:
        path, (problems, pending) = Path(args.denetle), check(args.denetle)
    else:
        import kapi
        kapi.WORK.mkdir(exist_ok=True)
        kapi.setup_path()
        try:
            print('derleme: ' + kapi.build(False))
        except kapi.Failed as e:
            sys.exit('derleme: %s' % e)
        path, problems, pending = package(kapi.EXE, kapi.LIBREQUAKE)
    for p in problems:
        print('YASAK: ' + p)
    for p in pending:
        print('BEKLEYEN KARAR: %s, id dosyasıyla aynı (DURUM.md)' % p)
    data = path.read_bytes()
    print('%s  %.1f MB  sha256 %s  %s' % (path, len(data) / 1e6, hashlib.sha256(data).hexdigest()[:16],
                                         'KALDI' if problems else 'temiz'))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
