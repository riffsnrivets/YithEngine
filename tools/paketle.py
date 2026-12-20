#!/usr/bin/env python3
"""Build the release zip of the example game and check what is in it.

    py -3 tools/paketle.py                  build yith.exe, write ciktilar/yith_ornek_<version>.zip, check it
    py -3 tools/paketle.py --denetle X.zip  only check X.zip

The check: nothing that must not be in a release (id data, old names), every DLL an exe or DLL asks for is in the
zip or part of Windows, and the game starts from an empty folder without and with a window, with only Windows
itself on PATH (kapi.start_release; a window opens, so the game must not be running).

The zip runs in an empty folder, without Quake: yith.exe and its DLLs, "zbase" (base data: the part of
LibreQuake the game needs, no maps, demos or music) and the example game in the engine's default game folder.
Game files come from the repository (what git knows, nothing else), LibreQuake from ZERO_LIBREQUAKE (see kapi.py).
The gate does the same with every zip. Same input, same bytes.
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import sys
import zipfile

import idscan
import kimlik_check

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
# DLLs that every Windows 10 and 11 has. A DLL that is neither here nor in the zip is an error, also when this
# computer has it: add a name only if it comes with Windows itself (not with a compiler, driver or runtime package)
SYSTEM_DLL = re.compile(r'(advapi32|bcrypt|cfgmgr32|comctl32|comdlg32|crypt32|dbghelp|dinput8|dwmapi|dxgi|gdi32|hid|imm32|iphlpapi'
                        r'|kernel32|msvcrt|ntdll|ole32|oleaut32|opengl32|psapi|rpcrt4|secur32|setupapi|shcore|shell32|shlwapi'
                        r'|ucrtbase|user32|uxtheme|version|winmm|ws2_32|(api|ext)-ms-win-[\w-]+)\.dll')
LQ_DOCS = ['COPYING', 'CREDITS', 'README-IMPORTANT-LICENCE-INFO', 'freedoom-docs/COPYING.adoc', 'freedoom-docs/CREDITS',
           'misc-docs/COPYING', 'misc-docs/LibreProgsDeluxe.md']
# LibreQuake files the example never opens: its maps (not the item boxes b_*), demos, other engines' files,
# and pop.lmp, the mark of a registered Quake: the same as id's, and this engine does not ask for it
LQ_SKIP = re.compile(r'maps/(?!b_)|.*\.dem$|gfx/pop\.lmp$|qwprogs\.dat$|default_(fte|darkplaces)\.cfg$')
# loose files next to its paks that its default.cfg executes or offers
LQ_LOOSE = ['style_ironwail_modern.cfg', 'style_ironwail_retro.cfg', 'zoom90.cfg', 'zoom120.cfg']

# contents that are the same as an id file and may be in a release, with the reasons
EXCEPTIONS = TOOLS / 'idscan_istisna.txt'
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
    files = {'yith.exe': exe, 'LICENSE': ROOT / 'LICENSE.txt', 'THIRD_PARTY.md': ROOT / 'THIRD_PARTY.md',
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


def dll_imports(data):
    """Names of the DLLs a 64 bit exe or DLL asks for, the delay-loaded ones too, lower case."""
    pe = struct.unpack_from('<I', data, 60)[0]
    sections, optional = struct.unpack_from('<H12xH', data, pe + 6)
    if data[pe:pe + 4] != b'PE\0\0' or struct.unpack_from('<H', data, pe + 24)[0] != 0x20b:
        raise ValueError('64 bit Windows programı değil')
    table = [struct.unpack_from('<4I', data, pe + 24 + optional + 40 * i + 8) for i in range(sections)]

    def offset(rva):
        for size, start, raw_size, raw in table:
            if start <= rva < start + max(size, raw_size):
                return rva - start + raw
        raise ValueError('bozuk DLL listesi')

    names = set()
    for directory, entry, name_at in ((1, 20, 12), (13, 32, 4)):      # imports, delay-loaded imports
        rva = struct.unpack_from('<I', data, pe + 24 + 112 + 8 * directory)[0]
        at = offset(rva) if rva else None
        while at is not None:
            name = struct.unpack_from('<I', data, at + name_at)[0]
            if not name:
                break
            start = offset(name)
            names.add(data[start:data.index(b'\0', start)].decode('latin1').lower())
            at += entry
    return names


def missing_dlls(files):
    """files: {name in the zip: bytes}. Every exe and DLL is looked at, so what a DLL in the zip asks for counts too."""
    own = {name.lower() for name in files}
    problems = []
    for name, data in sorted(files.items()):
        if name.lower().endswith(('.exe', '.dll')):
            try:
                needs = dll_imports(data)
            except (ValueError, struct.error) as e:
                problems.append('%s: DLL listesi okunamadı (%s)' % (name, e))
                continue
            problems += ['%s: %s ne pakette ne Windows\'un kendisinde' % (name, dll) for dll in sorted(needs)
                         if dll not in own and not SYSTEM_DLL.fullmatch(dll)]
    return problems


def check(path):
    """Return what must not be in a release."""
    data = Path(path).read_bytes()
    known = {}
    for name in idscan.LISTS:
        known.update(idscan.load_list(TOOLS / name))
    for key in idscan.load_list(EXCEPTIONS):
        known.pop(key, None)
    hits = []
    idscan.scan_bytes(data, 'zip', known, hits)
    problems = ['%s = %s' % h for h in hits]
    for name, sub in all_names(data):
        own = EXAMPLE / 'models' / re.split('[/:]', name)[-1]
        if DERIVED_NAME.search(name):
            problems.append('%s: id modelinden türetilmiş adı' % name)
        if PISTOL_NAME.search(name) and (not own.is_file() or own.read_bytes() != sub):
            problems.append('%s: depodaki tabanca değil' % name)
    problems += missing_dlls(dict(idscan.zip_entries(data)))
    return problems + kimlik_check.package(dict(all_names(data)), define('ZERO_DEFAULT_GAME'))


def package(exe, librequake):
    """Build and check the zip; return (path, problems)."""
    path = OUT / ('yith_ornek_%s.zip' % define('ZERO_ENGINE_VERSION'))
    write_zip(path, contents(exe, librequake))
    return path, check(path)


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(description='Örnek oyunun dağıtım zip\'i')
    ap.add_argument('--denetle', metavar='ZIP', help='yalnız bu zip\'i denetle')
    args = ap.parse_args()
    import kapi
    kapi.WORK.mkdir(exist_ok=True)
    if args.denetle:
        path, problems = Path(args.denetle), check(args.denetle)
    else:
        kapi.setup_path()
        try:
            print('derleme: ' + kapi.build(False))
        except kapi.Failed as e:
            sys.exit('derleme: %s' % e)
        path, problems = package(kapi.EXE, kapi.LIBREQUAKE)
    for p in problems:
        print('YASAK: ' + p)
    if not problems:
        try:
            print('açılış: ' + kapi.start_release(path))
        except kapi.Failed as e:
            problems = [str(e)]
            print('AÇILMADI: %s' % e)
    data = path.read_bytes()
    print('%s  %.1f MB  sha256 %s  %s' % (path, len(data) / 1e6, hashlib.sha256(data).hexdigest()[:16],
                                         'KALDI' if problems else 'temiz'))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
