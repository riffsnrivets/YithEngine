#!/usr/bin/env python3
"""Yith Engine gate: one command that says whether a commit is green.

    kapi                 build + headless smoke test + behaviour traces + release zip +
                         engine-free tests + repository checks,
                         then refresh ../yith.exe
    kapi --motorsuz      engine-free tests and repository checks only (what GitHub runs; needs no Quake data)
    kapi --temiz         same as kapi, after "make clean"

Exit code 0 = green. Logs of the last run: .kapi/*.log

The engine runs in throw-away game folders (.kapi/oyun with id data, .kapi/ozgur with LibreQuake),
never in qzero: nothing of the user's is renamed or hidden. Data is read from ZERO_BASEDIR (default:
two folders above the repository): id1/PAK0.PAK + PAK1.PAK and qzero/maps/e1m2.bsp + .lit (the e1m2
baseline was recorded on that map); LibreQuake 0.09 from ZERO_LIBREQUAKE (default:
ZERO_BASEDIR/librequake/v0.09-beta/full).
The engine allows one running copy with a window, so the traces run one after the other; the smoke
test (dedicated server, no window) and the engine-free tests run beside them.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

import kimlik_check
import paketle
from paketle import ENEMIES

ROOT = Path(__file__).resolve().parent.parent
QUAKE = ROOT / 'Quake'
TOOLS = ROOT / 'tools'
WORK = ROOT / '.kapi'
WINDOWS = os.name == 'nt'
MSYS = Path(os.environ.get('MSYS2_ROOT', r'C:\msys64'))
EXE = QUAKE / ('yith.exe' if WINDOWS else 'yith')
BASEDIR = Path(os.environ.get('ZERO_BASEDIR', ROOT.parent.parent))
LIBREQUAKE = Path(os.environ.get('ZERO_LIBREQUAKE', BASEDIR / 'librequake/v0.09-beta/full'))
TEST_WORKERS = 4
TRACE_TIMEOUT = 400
SMOKE_TIMEOUT = 300

STRICT = ['-std=c99', '-O2', '-Wall', '-Wextra', '-Wpedantic', '-ffp-contract=off', '-fno-fast-math']

# name, gcc flags, sources, [(arguments, working directory)]
C_TESTS = [
    ('phys', ['-std=c99', '-O2', '-Wall', '-Wextra', '-D_POSIX_C_SOURCE=200809L'],
     [TOOLS / 'phys/test_zero_phys.c', QUAKE / 'zero_phys.c'], [([], ROOT)]),
    ('pmove', STRICT,
     [QUAKE / 'zero_pmove.c', QUAKE / 'zero_pred.c', TOOLS / 'pmove/test_zero_pmove.c',
      TOOLS / 'pmove/test_reference.c'], [([], ROOT)]),
    ('lagcomp', STRICT,
     [QUAKE / 'zero_lagcomp.c', QUAKE / 'zero_pmove.c', TOOLS / 'lagcomp/test_zero_lagcomp.c'], [([], ROOT)]),
    ('resample', ['-O2'], [TOOLS / 'sound/test_resample.c', QUAKE / 'zero_resample.c'], [([], ROOT)]),
    ('weapons', ['-O2', '-w', '-I' + str(QUAKE / 'lua54'), '-include', 'string.h'],
     [TOOLS / 'weapons/lua_test_runner.c', *sorted((QUAKE / 'lua54').glob('l*.c'))],
     [([str(TOOLS / 'weapons' / t)], ROOT / 'sdk/example_lua') for t in ('test_weapons.lua', 'test_pickups.lua')]),
]
PY_TESTS = [TOOLS / p for p in ('test_idscan.py', 'test_paketle.py', 'cook/test_zcook.py', 'cook/test_zcook_iqm.py', 'cook/test_zcook_tex.py',
                                'zero_pipeline/test_zmdl_build.py', 'test_zmdl_lod.py')]
# scans of the repository itself: id data by content, the Lua API document, the TrenchBroom setup,
# the tool that starts a new game, the first-game guide, the engine's name in what a player sees
CHECKS = [TOOLS / p for p in ('idscan.py', 'api_check.py', 'maps/fgd_check.py', 'yeni_oyun_check.py', 'kilavuz_check.py', 'kimlik_check.py')]

# map, input script, baseline, data folder in .kapi
TRACES = [
    ('e1m1', 'trace_e1m1_combat.cfg', 'baseline_e1m1_combat_linux.txt', 'oyun'),
    ('e1m2', 'trace_e1m2.cfg', 'baseline_e1m2_linux.txt', 'oyun'),
    ('zero_test1', 'trace_zero_test1.cfg', 'baseline_zero_test1.txt', 'ozgur'),
]
SOLDIERS_ON_MAP = 8
# for an unpacked release: Windows itself and nothing else, so a missing DLL is noticed
BARE = {'PATH': os.pathsep.join([os.environ.get('SYSTEMROOT', '') + s for s in (r'\System32', '', r'\System32\Wbem')])}
# console lines that mean something is missing or broken
TROUBLE = re.compile(r"error|couldn't|could not|can't|cannot|not found|missing|no such|failed|unable|corrupt", re.I)
# ... except these, whole lines: files a game may have, the first start, no music, no IPX, a sound LibreQuake lacks
OPTIONAL = ("Couldn't load 'localization/loc_english.txt'", "couldn't exec autoexec.cfg", "couldn't exec config.cfg",
            "Couldn't find a cdrip for track 0", 'WIPX_Init: Unable to open control socket, IPX disabled',
            "Couldn't load sound/player/slimbrn2.wav")


class Failed(Exception):
    pass


def run(log, cmd, cwd=ROOT, timeout=900, env=None, hidden=False):
    """Run cmd, append its output to .kapi/<log>.log, return the output; raise Failed on a bad exit."""
    cmd = [str(c) for c in cmd]
    window = None
    if hidden and WINDOWS:      # the dedicated server opens its own console
        window = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=subprocess.SW_HIDE)
    with open(WORK / (log + '.log'), 'ab') as f:
        f.write(('$ %s\n' % subprocess.list2cmdline(cmd)).encode())
        f.flush()
        start = f.tell()
        try:
            code = subprocess.run(cmd, cwd=cwd, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                                  timeout=timeout, env={**os.environ, **(env or {})}, startupinfo=window).returncode
        except subprocess.TimeoutExpired:
            raise Failed('%d saniyede bitmedi' % timeout)
        except OSError as e:
            raise Failed(str(e))
    text = (WORK / (log + '.log')).read_bytes()[start:].decode('utf-8', 'replace')
    if code:
        raise Failed('çıkış kodu %d\n%s' % (code, '\n'.join('      ' + s for s in text.splitlines()[-15:])))
    return text


def summary(text):
    """Last line of a test's output, plus how many checks it skipped: a skip must not look like a pass."""
    lines = [s.strip() for s in text.splitlines() if s.strip()]
    counts = [int(n) for n in re.findall(r'\(skipped=(\d+)', text)]
    skips = sum(counts) + len(re.findall(r'^\s*skip: |SKIPPED', text, re.M))
    ran = re.findall(r'^Ran \d+ tests', text, re.M)
    last = ran[-1] if ran else (lines[-1] if lines else '')
    return last[:90] + ('  [%d ATLANDI]' % skips if skips else '')


def c_test(name, flags, sources, runs):
    exe = WORK / ('test_%s.exe' % name)
    run(name, ['gcc', *flags, '-I' + str(QUAKE), *sources, '-lm', '-o', exe])
    return ' | '.join(summary(run(name, [exe, *args], cwd=cwd)) for args, cwd in runs)


def py_test(path):
    return summary(run(path.stem, [sys.executable, '-B', path], cwd=path.parent, env={'PYTHONIOENCODING': 'utf-8'}))


def build(clean):
    make = 'make -f Makefile.w64 USE_SDL2=1' if WINDOWS else 'make USE_SDL2=1'
    command = ('%s clean && ' % make if clean else '') + make + ' -j8'
    shell = [MSYS / 'usr/bin/bash.exe', '-lc'] if WINDOWS else ['sh', '-c']
    out = run('derleme', [*shell, command], cwd=QUAKE, env={'MSYSTEM': 'MINGW64', 'CHERE_INVOKING': '1'})
    if not EXE.is_file():
        raise Failed('%s oluşmadı' % EXE.name)
    return '%s, %d uyarı' % (EXE.name, out.count('warning:'))


def prepare_games():
    """Fill .kapi/oyun and .kapi/ozgur; return the names of the maps LibreQuake has."""
    quake, free = WORK / 'oyun', WORK / 'ozgur'
    game = free / 'iz_zero_test1'
    wanted = [(BASEDIR / 'id1' / p, quake / 'id1' / p) for p in ('PAK0.PAK', 'PAK1.PAK')]
    wanted += [(LIBREQUAKE / 'id1' / p, free / 'id1' / p) for p in ('pak0.pak', 'pak1.pak')]
    wanted += [(BASEDIR / 'qzero' / f, quake / 'iz_e1m2' / f) for f in ('maps/e1m2.bsp', 'maps/e1m2.lit')]
    wanted += [(f, game / 'models' / f.name) for f in ENEMIES]
    wanted += [(TOOLS / 'trace' / cfg, WORK / data / ('iz_' + level) / 'iz.cfg') for level, cfg, _, data in TRACES]
    shutil.copytree(ROOT / 'sdk/example_lua', game)
    for source, target in wanted:
        if not source.is_file():
            raise Failed('%s yok (ZERO_BASEDIR, ZERO_LIBREQUAKE doğru mu?)' % source)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    return [m for p in ('pak0.pak', 'pak1.pak') for m in pak_maps(free / 'id1' / p)]


def pak_maps(pak):
    """Playable maps in a .pak (maps/b_*.bsp are item boxes)."""
    data = pak.read_bytes()
    _, start, size = struct.unpack_from('<4sii', data)
    names = [data[i:i + 56].split(b'\0')[0].decode('latin1') for i in range(start, start + size, 64)]
    return [m.group(1) for m in (re.fullmatch(r'maps/(?!b_)(\w+)\.bsp', n) for n in names) if m]


def engine_path():
    # the DLLs the game ships with, then the ones in the repository
    dlls = [ROOT.parent, ROOT / 'Windows/SDL2/lib64', ROOT / 'Windows/codecs/x64']
    return {'PATH': os.pathsep.join([*map(str, dlls), os.environ['PATH']])}


def smoke(log, maps, game=None, soldiers=0, installed=None):
    """Dedicated server, no window: load every map, let it run, and see that the server is still on it.
    installed: folder of an unpacked release, started as a double click would: no arguments about data, only its own DLLs."""
    base = installed or WORK / 'ozgur'
    script = ''.join('map %s\n%sstatus\n' % (m, 'wait\n' * (100 if soldiers else 10)) for m in maps)
    (base / (game or 'id1') / 'duman.cfg').write_text(script + ('edicts\n' if soldiers else '') + 'quit\n')
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:     # a dedicated server insists on a port
        s.bind(('127.0.0.1', 0))
        port = s.getsockname()[1]
    data = [] if installed else ['-basedir', base, *(['-game', game] if game else [])]
    out = run(log, [base / 'yith.exe' if installed else EXE, '-dedicated', '2', '-ip', '127.0.0.1', '-port', port, '-noipx', *data,
                    '+exec', 'duman.cfg'],
              cwd=base, timeout=SMOKE_TIMEOUT, env=BARE if installed else engine_path(), hidden=True)
    ran = re.findall(r'^map: +(\w+)', out, re.M)
    if ran != maps:
        raise Failed('açılmayan harita: %s' % (', '.join(m for m in maps if m not in ran) or 'sıra farklı'))
    alive = len(re.findall(r'^classname +monster_soldier_lua', out, re.M))
    if alive != soldiers:
        raise Failed('%d asker bekleniyordu, %d var' % (soldiers, alive))
    return '%d harita penceresiz açıldı' % len(maps) + (', %d asker' % alive if soldiers else '')


def trace(level, cfg, baseline, data):
    base, game = WORK / data, 'iz_' + level
    name = re.search(r'^z_svtrace (\S+)', (TOOLS / 'trace' / cfg).read_text(), re.M).group(1)
    run(game, [EXE, '-basedir', base, '-game', game, '-window', '-nomouse', '-nosplash', '+cl_zpredict', '0',
               '+map', level, '+exec', 'iz.cfg'], cwd=base, timeout=TRACE_TIMEOUT, env=engine_path())
    result = base / game / 'traces' / (name + '.txt')
    if not result.is_file():
        raise Failed('iz dosyası oluşmadı; Yith Engine zaten açıksa kapatıp yeniden dene')
    want = (TOOLS / 'trace' / baseline).read_text().splitlines()
    got = result.read_text().splitlines()
    for i, (a, b) in enumerate(zip(want, got)):
        if a != b:
            raise Failed('FARKLI: ilk fark %d. satırda (beklenen "%s", çıkan "%s")' % (i + 1, a, b))
    if len(want) != len(got):
        raise Failed('FARKLI: %d kare bekleniyordu, %d çıktı' % (len(want), len(got)))
    return '%d kare AYNI' % len(got)


def eight_points():
    """Play the example game from the menu to its end screen in two runs (tools/oyun) and check card M2a's list."""
    base, game = WORK / 'ozgur', 'oyun'
    scripts = base / game / 'scripts'
    shutil.copytree(ROOT / 'sdk/example_lua', base / game)
    for f in ENEMIES:
        shutil.copyfile(f, base / game / 'models' / f.name)
    for side, name in (('server', 'oyun'), ('client', 'hud')):     # the real scripts, wrapped to print their state
        (scripts / side / 'main.lua').rename(scripts / side / (name + '.lua'))
        shutil.copyfile(TOOLS / 'oyun' / (side + '_main.lua'), scripts / side / 'main.lua')
    shutil.copyfile(TOOLS / 'oyun/bot.lua', scripts / 'server/bot.lua')
    part = {}       # "ADIM x" closes part x
    for n in (1, 2):
        log, script = base / 'qconsole.log', 'kosu%d.txt' % n
        shutil.copyfile(TOOLS / 'oyun' / script, base / game / script)
        log.unlink(missing_ok=True)
        run('oyun', [EXE, '-basedir', base, '-game', game, '-window', '-nomouse', '-condebug', '+z_script', script],
            cwd=base, timeout=TRACE_TIMEOUT, env=engine_path())
        if not log.is_file():
            raise Failed('günlük oluşmadı; Yith Engine zaten açıksa kapatıp yeniden dene')
        shutil.copyfile(log, WORK / ('oyun_kosu%d.log' % n))
        lines = []
        for line in log.read_text('utf-8', 'replace').splitlines():
            if line.startswith('ADIM '):
                part[line[5:].strip()], lines = lines, []
            else:
                lines.append(line.strip())

    def states(name):
        found = [dict(kv.split('=') for kv in s.split()[1:]) for s in part.get(name, []) if s.startswith('DURUM ')]
        return found or [{}]

    def ends(name, **want):
        return all(states(name)[-1].get(k) == v for k, v in want.items())

    def has(name, text):
        return any(text in s for s in part.get(name, []))

    def same(a, b):     # all but the number of enemies
        return {**a, 'dusman': 0} == {**b, 'dusman': 0}

    health = int(states('can')[-1].get('can', 0))
    first = int(states('yeni_oyun')[-1].get('dusman', 0))       # enemies in level 1
    saved, loaded = states('oda2')[-1], states('yuklendi')
    points = [
        ('menüden yeni oyun', has('yeni_oyun', 'OLAY harita oda1') and first > 1 and ends('yeni_oyun', can='100', sahip='1')),
        ('1. silah düşmanı öldürür', ends('balta', silah='1', dusman=str(first - 1))),
        ('2. silah yerden alınır, geçilir', ends('yerden', silah='1', sahip='1+2') and ends('tabanca', silah='2')),
        ('can toplanır, HUD gösterir', int(states('tabanca')[-1].get('can', 0)) < health and has('can', 'HEALTH %d |' % health)),
        ('ölünce yeniden başlama', int(states('oldu')[-1].get('can', 1)) <= 0 and has('yeniden', 'OLAY harita oda1')
         and ends('yeniden', can='100', sahip='1', dusman=str(first))),
        ('1. bölüm biter, 2. bölümde envanter korunur', has('yol1', 'OLAY yol bitti') and ends('yol1', dusman='0')
         and has('oda2', 'OLAY harita oda2') and same(states('oda2')[0], states('yol1')[-1])),
        ('kaydet, çık, yükle: aynı durum', saved != {} and loaded[0] == saved and states('tazelendi')[0] == loaded[-1]
         and int(saved['dusman']) > 1),
        ('2. bölüm biter, bitiş ekranı', has('yol2', 'OLAY yol bitti') and ends('yol2', dusman='0') and has('son', 'THE END') and has('bastan', 'OLAY harita oda1') and ends('bastan', can='100', sahip='1')),
    ]
    bad = ['%d. %s' % (i, text) for i, (text, ok) in enumerate(points, 1) if not ok]
    if bad:
        raise Failed('%d/8, olmayan: %s (günlük: oyun_kosu1.log, oyun_kosu2.log)' % (8 - len(bad), '; '.join(bad)))
    return '8/8 madde: menü, balta, tabanca, can, ölüm, 2. bölüm, kayıt, bitiş'


def release():
    """Build the release zip, check its contents and DLLs, then start it."""
    path, problems = paketle.package(EXE, LIBREQUAKE)
    if problems:
        raise Failed('paket denetimi: ' + '; '.join(problems))
    return '%s %.1f MB, DLL listesi tam, %s' % (path.name, path.stat().st_size / 1e6, start_release(path))


def start_release(path):
    """Unpack a release zip into an empty folder and start it there, with only Windows itself on PATH: first without
    a window, then from the menu. paketle.py calls this too."""
    for name in ('paket', 'paket_surum', 'paket_pencere'):      # run() appends, and the logs are read below
        (WORK / (name + '.log')).unlink(missing_ok=True)
    game, maps = paketle.define('ZERO_DEFAULT_GAME'), ['oda1', 'oda2']
    with tempfile.TemporaryDirectory(prefix='zero paket ', ignore_cleanup_errors=True) as tmp:
        folder = Path(tmp)
        with zipfile.ZipFile(path) as z:
            z.extractall(folder)
        legal = run('paket_surum', [folder / 'yith.exe', '-version'], cwd=folder, timeout=30, env=BARE)
        if '%s %s' % (paketle.define('ZERO_ENGINE_NAME'), paketle.define('ZERO_ENGINE_VERSION')) not in legal or 'Id Software' not in legal:
            raise Failed('-version: sürüm ya da telif satırları yok')
        smoke('paket', maps, game, installed=folder)
        # the same with a window, from the menu: what only the client loads
        (folder / game / 'duman.txt').write_text('wait 20\nkey enter\nwait 5\nkey enter\n' + ''.join(
            '%singame %s\nwait 100\necho PAKET %s\n' % ('map oda2\n' if m == 'oda2' else '', m, m) for m in maps) + 'quit\n')
        run('paket', [folder / 'yith.exe', '-window', '-nomouse', '-condebug', '+z_script', 'duman.txt'], cwd=folder,
            timeout=TRACE_TIMEOUT, env=BARE)
        console = folder / 'qconsole.log'
        if not console.is_file():
            raise Failed('günlük oluşmadı; Yith Engine zaten açıksa kapatıp yeniden dene')
        shutil.copyfile(console, WORK / 'paket_pencere.log')
    text = [(WORK / f).read_text('utf-8', 'replace') for f in ('paket.log', 'paket_pencere.log')]
    if re.findall(r'^PAKET (\w+)', text[1], re.M) != maps:
        raise Failed('menüden oyun açılmadı (günlük: paket_pencere.log)')
    bad = [s.strip() for t in text for s in t.splitlines() if TROUBLE.search(s) and s.strip() not in OPTIONAL]
    if bad:
        raise Failed('%d hata satırı, ilki: %s' % (len(bad), bad[0]))
    bad = [s for t in text for s in kimlik_check.console(t)]
    if bad:
        raise Failed('konsolda "Quake" ya da eski ad, %d satır, ilki: %s' % (len(bad), bad[0]))
    return 'boş klasörde, araçsız PATH ile penceresiz ve pencereli açıldı, hata 0'


def step(name, fn, *args):
    t = time.monotonic()
    try:
        ok, text = True, fn(*args)
    except Failed as e:
        ok, text = False, str(e)
    print('%-6s %-18s %5.1f sn  %s' % ('GEÇTİ' if ok else 'KALDI', name, time.monotonic() - t, text), flush=True)
    return ok


def engine_steps(clean, tests):
    if not step('derleme', build, clean):
        return False
    try:
        maps = prepare_games()
    except Failed as e:
        print('KALDI  oyun klasörleri: %s' % e, flush=True)
        return False
    jobs = [tests.submit(step, 'duman zero_test1', smoke, 'duman', ['oda1', 'oda2', 'zero_test1'], 'iz_zero_test1', SOLDIERS_ON_MAP),
            tests.submit(step, 'duman LibreQuake', smoke, 'duman_lq', maps)]
    ok = all([step('sekiz madde', eight_points), step('paket', release)] + [step('iz ' + t[0], trace, *t) for t in TRACES])
    return all([j.result() for j in jobs]) and ok


def setup_path():
    if WINDOWS:     # gcc for the C tests; test_zcook_iqm.py looks for it on PATH too
        os.environ['PATH'] = str(MSYS / 'mingw64/bin') + os.pathsep + os.environ['PATH']


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(prog='kapi', description='Yith Engine kapısı')
    ap.add_argument('--motorsuz', action='store_true', help='yalnız motorsuz testler')
    ap.add_argument('--temiz', action='store_true', help='derlemeden önce make clean')
    args = ap.parse_args()

    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir()
    setup_path()

    t = time.monotonic()
    with ThreadPoolExecutor(TEST_WORKERS) as tests:
        jobs = [tests.submit(step, c[0], c_test, *c) for c in C_TESTS]
        jobs += [tests.submit(step, p.stem, py_test, p) for p in PY_TESTS + CHECKS]
        ok = args.motorsuz or engine_steps(args.temiz, tests)
        ok = all([j.result() for j in jobs]) and ok

    if ok and not args.motorsuz and WINDOWS:
        target = ROOT.parent / 'yith.exe'
        try:
            shutil.copy2(EXE, target)
            print('%s yenilendi' % target)
        except OSError as e:
            print('UYARI: %s yenilenemedi: %s' % (target, e))
            ok = False
    print('\nKAPI %s (%.0f sn)%s' % ('YEŞİL' if ok else 'KIRMIZI', time.monotonic() - t,
                                    '' if ok else '  günlükler: %s' % WORK))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
