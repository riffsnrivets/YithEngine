#!/usr/bin/env python3
"""kimlik_check: what a player sees says "Yith Engine", and neither "Quake" nor the engine's old name.

    py -3 tools/kimlik_check.py         the engine's string literals, the SDK texts, the version numbers (no engine, no data)

paketle.py calls package() for the texts and menu pictures of a release; kapi.py calls console() for what the engine
printed in it. Not looked at: licence files and provenance notes (they have to name Quake), comments in the C source,
progs.dat (LibreQuake's end texts, only on LibreQuake's own maps, which no release contains).
Exit 0 = ok, 1 = problems.
"""
import hashlib
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
NAMES = re.compile(r'quake|zero[ _]?engine|zero\.exe', re.I)

# literals of the engine that contain the name and are not shown, or have to stay
LITERALS = {
    'exec quake.rc\\n': 'the start-up file every game folder has; cmd.c does not print its name',
    'quake.rc': 'the same, where cmd.c leaves it out',
    'QUAKE': 'network protocol: sent and compared, not shown',
    'INTERQUAKEMODEL': 'magic of the IQM format',
    '%s/quakespasm.pak': 'optional file of the base engine', '%s/QuakeEX.kpf': 'optional file of the 2021 release',
    'r_viewmodel_quake': 'cvar, saved in config files',
    'Library/Application Support/QuakeSpasm': 'user folder', 'QuakeSpasm': 'user folder', '.quakespasm': 'user folder',
    'ZeroEngine_SingleInstance': 'name of a mutex',
    'based on QuakeSpasm ': '-version: origin', 'Copyright (C) 2010-2019 QuakeSpasm developers\\n': '-version: copyright',
}
# C source, in order: comments, #include lines, character constants, string literals
TOKENS = re.compile(r'''/\*.*?\*/|//[^\n]*|^[ \t]*\#[ \t]*include[^\n]*|'(?:\\.|[^'\\\n])+'|"((?:\\.|[^"\\\n])*)"''', re.S | re.M)

TEXTS = ('.md', '.txt', '.cfg', '.rc', '.lua', '.cmd')
LEGAL = re.compile(r'(^|/)(LICENSE|THIRD_PARTY\.md|KAYNAK\.md)$|/docs/')
# in texts: the start-up file; a setting of another engine in LibreQuake's configuration (sdk/example_lua/quake.rc
# keeps it off the console)
ALLOWED = re.compile(r'quake\.rc|cl_particles_quake|r_viewmodel_quake', re.I)
# in texts of the repository also: its address, its folders, the data it runs on
PLACES = re.compile(r'github\.com/\S+|C:\\Quake Zero(\\zero_engine)?|LibreQuake|ZERO_LIBREQUAKE', re.I)
# pictures of LibreQuake 0.09 that show a name: looked at one by one, 20 December 2026 (tools/kimlik/ciz.py replaces them)
PICTURES = ('gfx/ttl_main.lmp', 'gfx/help0.lmp')


def literals(source):
    return [(source.count('\n', 0, m.start()) + 1, m.group(1)) for m in TOKENS.finditer(source) if m.group(1)]


def named(name, text, allowed=ALLOWED):
    """Lines of a text that contain a name."""
    bad = []
    for n, line in enumerate(text.splitlines(), 1):
        if name.endswith(('.cfg', '.rc')):      # a comment of a configuration file is not shown
            line = re.sub(r'(^|\s)//.*', '', line)
        if NAMES.search(allowed.sub('', line)):
            bad.append('%s:%d: %s' % (name, n, line.strip()[:100]))
    return bad


def engine():
    bad, used = [], set()
    for path in sorted((ROOT / 'Quake').glob('*.[chm]')):
        for n, text in literals(path.read_text('latin1')):
            if text in LITERALS:
                used.add(text)
            elif NAMES.search(text):
                bad.append('Quake/%s:%d: "%s"' % (path.name, n, text))
    return bad + ['artık yok, LITERALS listesinden çıkar: "%s"' % t for t in LITERALS if t not in used]


def versions():
    """Windows/yith.rc repeats the name and the version of Quake/zero.h."""
    name, version = re.findall(r'^#define\s+ZERO_ENGINE_(?:NAME|VERSION)\s+"([^"]+)"', (ROOT / 'Quake/zero.h').read_text('latin1'), re.M)
    rc = (ROOT / 'Windows/yith.rc').read_text('utf-8')
    want = {'ProductName': name, 'FileDescription': name, 'ProductVersion': version, 'FileVersion': version}
    return ['Windows/yith.rc: %s "%s" değil' % kv for kv in want.items() if 'VALUE "%s", "%s"' % kv not in rc]


def sdk():
    bad = []
    files = [p for p in sorted((ROOT / 'sdk/example_lua').rglob('*')) if p.is_file()] + [ROOT / 'tools/paket/OKUBENI.txt']
    for p in files:
        name = p.relative_to(ROOT).as_posix()
        if p.suffix in TEXTS and not LEGAL.search(name):
            bad += named(name, p.read_text('utf-8'), re.compile(ALLOWED.pattern + '|' + PLACES.pattern, re.I))
    return bad


def package(files, game):
    """files: {name in the zip: bytes}, files in a pak as 'x/pak0.pak:name'. What the game folder has hides the base's."""
    bad = []
    for name, data in files.items():
        base, _, inner = name.partition(':')
        own = files.get('%s/%s' % (game, inner)) if inner and not base.startswith(game + '/') else None
        if inner in PICTURES and (own is None or hashlib.sha256(own).digest() == hashlib.sha256(data).digest()):
            bad.append('%s: adı gösteren resim, %s klasöründe karşılığı yok' % (name, game))
        if (inner or name).endswith(TEXTS) and own is None and not LEGAL.search(inner or name):
            text = re.sub(r'https?://\S+', '', data.decode('utf-8', 'replace'))
            bad += named(name, text)
    return bad


def console(text):
    """Lines the engine printed that name Quake."""
    return [s.strip() for s in text.splitlines() if not s.startswith('$ ') and NAMES.search(s)]


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    bad = engine() + versions() + sdk()
    for b in bad:
        print('KİMLİK: ' + b)
    print('kimlik_check: %d sorun' % len(bad))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
