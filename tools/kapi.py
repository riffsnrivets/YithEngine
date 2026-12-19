#!/usr/bin/env python3
"""Zero Engine gate: one command that says whether a commit is green.

    kapi                 build + behaviour traces + engine-free tests + repository checks, then refresh ../zero.exe
    kapi --motorsuz      engine-free tests and repository checks only (what GitHub runs; needs no Quake data)
    kapi --temiz         same as kapi, after "make clean"

Exit code 0 = green. Logs of the last run: .kapi/*.log

The traces run in a throw-away game folder (.kapi/oyun), never in qzero: nothing of the user's
is renamed or hidden. Quake data is read from ZERO_BASEDIR (default: two folders above the
repository): id1/PAK0.PAK + PAK1.PAK and qzero/maps/e1m2.bsp + .lit (the e1m2 baseline was
recorded on that map). The engine allows one running copy, so the traces run one after the other;
the engine-free tests run beside the build and the traces.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parent.parent
QUAKE = ROOT / 'Quake'
TOOLS = ROOT / 'tools'
WORK = ROOT / '.kapi'
WINDOWS = os.name == 'nt'
MSYS = Path(os.environ.get('MSYS2_ROOT', r'C:\msys64'))
EXE = QUAKE / ('zero.exe' if WINDOWS else 'zero')
BASEDIR = Path(os.environ.get('ZERO_BASEDIR', ROOT.parent.parent))
TEST_WORKERS = 4
TRACE_TIMEOUT = 400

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
PY_TESTS = [TOOLS / p for p in ('test_idscan.py', 'cook/test_zcook.py', 'cook/test_zcook_iqm.py', 'cook/test_zcook_tex.py',
                                'zero_pipeline/test_zmdl_build.py', 'test_zmdl_lod.py')]
# scans of the repository itself: id data by content, the Lua API document, the TrenchBroom setup
CHECKS = [TOOLS / p for p in ('idscan.py', 'api_check.py', 'maps/fgd_check.py')]

# map, input script, baseline, files copied from qzero
TRACES = [
    ('e1m1', 'trace_e1m1_combat.cfg', 'baseline_e1m1_combat_linux.txt', []),
    ('e1m2', 'trace_e1m2.cfg', 'baseline_e1m2_linux.txt', ['maps/e1m2.bsp', 'maps/e1m2.lit']),
]


class Failed(Exception):
    pass


def run(log, cmd, cwd=ROOT, timeout=900, env=None):
    """Run cmd, append its output to .kapi/<log>.log, return the output; raise Failed on a bad exit."""
    cmd = [str(c) for c in cmd]
    with open(WORK / (log + '.log'), 'ab') as f:
        f.write(('$ %s\n' % subprocess.list2cmdline(cmd)).encode())
        f.flush()
        start = f.tell()
        try:
            code = subprocess.run(cmd, cwd=cwd, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                                  timeout=timeout, env={**os.environ, **(env or {})}).returncode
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


def prepare_traces():
    base = WORK / 'oyun'
    (base / 'id1').mkdir(parents=True)
    wanted = [(BASEDIR / 'id1' / p, base / 'id1' / p) for p in ('PAK0.PAK', 'PAK1.PAK')]
    for level, cfg, _, files in TRACES:
        wanted.append((TOOLS / 'trace' / cfg, base / ('iz_' + level) / 'iz.cfg'))
        wanted += [(BASEDIR / 'qzero' / f, base / ('iz_' + level) / f) for f in files]
    for source, target in wanted:
        if not source.is_file():
            raise Failed('%s yok (ZERO_BASEDIR doğru mu?)' % source)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    return base


def trace(base, level, cfg, baseline):
    game = 'iz_' + level
    name = re.search(r'^z_svtrace (\S+)', (TOOLS / 'trace' / cfg).read_text(), re.M).group(1)
    # the DLLs the game ships with, then the ones in the repository
    dlls = [ROOT.parent, ROOT / 'Windows/SDL2/lib64', ROOT / 'Windows/codecs/x64']
    path = os.pathsep.join([*map(str, dlls), os.environ['PATH']])
    run(game, [EXE, '-basedir', base, '-game', game, '-window', '-nomouse', '+cl_zpredict', '0',
               '+map', level, '+exec', 'iz.cfg'], cwd=base, timeout=TRACE_TIMEOUT, env={'PATH': path})
    result = base / game / 'traces' / (name + '.txt')
    if not result.is_file():
        raise Failed('iz dosyası oluşmadı; Zero Engine zaten açıksa kapatıp yeniden dene')
    want = (TOOLS / 'trace' / baseline).read_text().splitlines()
    got = result.read_text().splitlines()
    for i, (a, b) in enumerate(zip(want, got)):
        if a != b:
            raise Failed('FARKLI: ilk fark %d. satırda (beklenen "%s", çıkan "%s")' % (i + 1, a, b))
    if len(want) != len(got):
        raise Failed('FARKLI: %d kare bekleniyordu, %d çıktı' % (len(want), len(got)))
    return '%d kare AYNI' % len(got)


def step(name, fn, *args):
    t = time.monotonic()
    try:
        ok, text = True, fn(*args)
    except Failed as e:
        ok, text = False, str(e)
    print('%-6s %-18s %5.1f sn  %s' % ('GEÇTİ' if ok else 'KALDI', name, time.monotonic() - t, text), flush=True)
    return ok


def engine_steps(clean):
    if not step('derleme', build, clean):
        return False
    try:
        base = prepare_traces()
    except Failed as e:
        print('KALDI  iz testi: %s' % e, flush=True)
        return False
    return all([step('iz ' + level, trace, base, level, cfg, baseline) for level, cfg, baseline, _ in TRACES])


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    ap = argparse.ArgumentParser(prog='kapi', description='Zero Engine kapısı')
    ap.add_argument('--motorsuz', action='store_true', help='yalnız motorsuz testler')
    ap.add_argument('--temiz', action='store_true', help='derlemeden önce make clean')
    args = ap.parse_args()

    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir()
    if WINDOWS:     # gcc for the C tests; test_zcook_iqm.py looks for it on PATH too
        os.environ['PATH'] = str(MSYS / 'mingw64/bin') + os.pathsep + os.environ['PATH']

    t = time.monotonic()
    with ThreadPoolExecutor(TEST_WORKERS) as tests:
        jobs = [tests.submit(step, c[0], c_test, *c) for c in C_TESTS]
        jobs += [tests.submit(step, p.stem, py_test, p) for p in PY_TESTS + CHECKS]
        ok = args.motorsuz or engine_steps(args.temiz)
        ok = all([j.result() for j in jobs]) and ok

    if ok and not args.motorsuz and WINDOWS:
        target = ROOT.parent / 'zero.exe'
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
