#!/usr/bin/env python3
"""Tests for zcook.py.  Run: python3 test_zcook.py   (exit code 1 on failure; stdlib only)

Works on temporary copies: synthetic content (textures, .mdl, .wav, broken and over-protected
models) plus the real repo models tools/iqm/soldier and tools/iqm/robot.
"""
import contextlib
import hashlib
import io
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import zcook  # noqa: E402
import zcook_iqm  # noqa: E402
import zcook_tex  # noqa: E402

TMP = tempfile.mkdtemp(prefix='zcook_test_')
REAL = {'soldier': os.path.join(TOOLS, 'iqm', 'soldier'), 'robot': os.path.join(TOOLS, 'iqm')}
passed = failed = 0


def check(name, ok, detail=''):
    global passed, failed
    if ok:
        passed += 1
        print('  ok   %s' % name)
    else:
        failed += 1
        print('  FAIL %s %s' % (name, detail))


# ------------------------------------------------------------------ content

def picture(width, height, seed=0):
    data = bytearray()
    for y in range(height):
        for x in range(width):
            data += bytes(((x * 7 + seed) & 255, (y * 5 + seed * 3) & 255, (x * y + seed) & 255, 255))
    return zcook_tex.Image(width, height, data)


def put(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.exists(path):
        os.chmod(path, stat.S_IRUSR | stat.S_IWUSR)
    with open(path, 'wb') as f:
        f.write(data)


def put_png(path, w, h, seed=0):
    put(path, zcook_tex.encode_png(picture(w, h, seed)))


def put_tga(path, w, h, seed=0):
    put(path, zcook_tex.encode_tga(picture(w, h, seed)))


def mdl_bytes(tris, verts, frames, sw, sh):
    head = b'IDPO' + struct.pack('<i', 6) + struct.pack('<10f', *([1.0] * 10))
    head += struct.pack('<6i', 1, sw, sh, verts, tris, frames) + struct.pack('<iif', 0, 0, 1.0)
    return head + b'\0' * 64


def wav_bytes(seconds=0.5, rate=11025):
    pcm = b'\x80' * int(seconds * rate)
    fmt = struct.pack('<HHIIHH', 1, 1, rate, rate, 1, 8)
    return b'RIFF' + struct.pack('<I', 4 + 8 + 16 + 8 + len(pcm)) + b'WAVE' + b'fmt ' + struct.pack('<I', 16) + fmt \
        + b'data' + struct.pack('<I', len(pcm)) + pcm


def copy_real(game, name, as_name=None):
    as_name = as_name or name
    for ext in ('.iqm', '.zsk', '.png'):
        src = os.path.join(REAL[name], name + ext)
        dst = os.path.join(game, 'models', as_name + ext)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)


def strict_zsk():
    """soldier.zsk plus attachments on bones the cooker would remove: too many protected bones for rung 0."""
    with open(os.path.join(REAL['soldier'], 'soldier.zsk'), encoding='utf-8', newline='') as f:
        text = f.read()
    data = open(os.path.join(REAL['soldier'], 'soldier.iqm'), 'rb').read()
    _o, _z, info = zcook_iqm.cook(data, text, max_bones=20)
    extra = ''.join('attachment extra%d %s 0 0 0\n' % (i, b) for i, b in enumerate(sorted(info['removed_bones'])[:3]))
    return text + extra


def build_game(name, full=True):
    game = os.path.join(TMP, name)
    copy_real(game, 'soldier')
    copy_real(game, 'robot')
    put_png(os.path.join(game, 'textures', 'big.png'), 300, 200)
    put_tga(os.path.join(game, 'textures', 'huge.tga'), 600, 40, 1)
    put_png(os.path.join(game, 'textures', 'small.png'), 64, 64, 2)
    if full:
        put(os.path.join(game, 'models', 'thing.mdl'), mdl_bytes(600, 400, 5, 256, 128))
        put(os.path.join(game, 'sound', 'hit.wav'), wav_bytes())
        put(os.path.join(game, 'models', 'bad.iqm'), b'this is not a model')
        shutil.copyfile(os.path.join(REAL['soldier'], 'soldier.iqm'), os.path.join(game, 'models', 'strict.iqm'))
        put(os.path.join(game, 'models', 'strict.zsk'), strict_zsk().encode('utf-8'))
        put_png(os.path.join(game, 'models', 'yedek', 'old.png'), 256, 256)
        put_png(os.path.join(game, 'textures', 'Backup_2025', 'x.png'), 300, 300)
        put_png(os.path.join(game, 'models', 'rung2', 'inner.png'), 256, 256)
        put(os.path.join(game, 'rung1', 'models', 'zzz.iqm'), open(os.path.join(REAL['robot'], 'robot.iqm'), 'rb').read())
        put_png(os.path.join(game, 'rung0', 'textures', 'ghost.png'), 32, 32, 3)
        put_png(os.path.join(game, 'textures', 'wide.png'), 256, 256, 4)
        put_png(os.path.join(game, 'rung0', 'textures', 'wide.png'), 64, 64, 5)     # foreign, fits
    return game


def snapshot(game):
    out = {}
    for folder, _dirs, names in os.walk(game):
        for n in names:
            p = os.path.join(folder, n)
            rel = os.path.relpath(p, game).replace(os.sep, '/')
            with open(p, 'rb') as f:
                out[rel] = (hashlib.sha256(f.read()).hexdigest(), os.stat(p).st_mtime_ns)
    return out


def rung_tree(game):
    snap = snapshot(game)
    return {k: v[0] for k, v in snap.items() if k.startswith('rung')}


def run(*argv):
    buf = io.StringIO()
    err = io.StringIO()
    with contextlib.redirect_stderr(err):
        try:
            code = zcook.main(list(argv), out=buf)
        except SystemExit as exc:
            code = exc.code
    return code, buf.getvalue() + err.getvalue()


def zc(game, *more, rung='0'):
    args = ['--game-dir', game] + (['--rung', rung] if rung is not None else []) + ['--no-timestamp'] + list(more)
    return run(*args)


def report(game, rung=0):
    with open(os.path.join(game, 'rung%d' % rung, 'zcook_report.json'), encoding='utf-8') as f:
        return json.load(f)


def manifest(game, rung=0):
    with open(os.path.join(game, 'rung%d' % rung, '.zcook.json'), encoding='utf-8') as f:
        return json.load(f)


def row(rep, path):
    for r in rep['assets']:
        if r['path'] == path:
            return r
    return None


def changed(a, b):
    return sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))


def sleep_tick():
    time.sleep(0.02)        # mtime_ns must move for a rewritten file


# ------------------------------------------------------------------ tests

def test_usage():
    print('[usage / exit codes]')
    game = build_game('usage', full=False)
    check('no arguments: exit 2', run()[0] == 2)
    check('--rung 7: exit 2', run('--game-dir', game, '--rung', '7')[0] == 2)
    check('--rung and --all together: exit 2', run('--game-dir', game, '--rung', '0', '--all')[0] == 2)
    check('neither --rung nor --all: exit 2', run('--game-dir', game)[0] == 2)
    check('missing game dir: exit 2', run('--game-dir', os.path.join(TMP, 'nope'), '--rung', '0')[0] == 2)
    put(os.path.join(game, 'rung0', '.zcook.json'), b'{ broken')
    before = snapshot(game)
    code, text = zc(game)
    check('corrupt manifest: exit 2, nothing written', code == 2 and snapshot(game) == before and 'manifest' in text,
          text[-300:])
    os.remove(os.path.join(game, 'rung0', '.zcook.json'))
    code, text = zc(game, '--all', rung=None)
    check('clean content, everything cookable fits after the run: exit 0', code == 0, text[-400:])
    blocker = os.path.join(game, 'rung0', 'textures', 'small.png')
    put_png(os.path.join(game, 'textures', 'small.png'), 200, 200, 2)
    put_png(blocker, 200, 200, 6)
    data = open(blocker, 'rb').read()
    code, text = zc(game)
    check('foreign over-budget file at a target: left alone, still over budget, exit 1',
          code == 1 and open(blocker, 'rb').read() == data
          and any(o['path'] == 'textures/small.png' for o in report(game)['over_budget']), text[-300:])
    os.remove(blocker)
    put_png(os.path.join(game, 'textures', 'small.png'), 64, 64, 2)
    man = manifest(game)
    man['files']['../../escape.png'] = dict(next(iter(man['files'].values())))
    put(os.path.join(game, 'rung0', '.zcook.json'), json.dumps(man).encode('ascii'))
    code, text = zc(game)
    check('manifest entry with an unsafe path: exit 2, nothing removed', code == 2 and 'unsafe' in text, text[-300:])
    os.remove(os.path.join(game, 'rung0', '.zcook.json'))
    shutil.rmtree(os.path.join(game, 'rung0'))
    put(os.path.join(game, 'models', 'thing.mdl'), mdl_bytes(5000, 900, 3, 1024, 1024))
    code, text = zc(game)
    rep = report(game)
    check('over-budget .mdl (no cooker) is listed but does not fail the run: exit 0',
          code == 0 and any(o['path'] == 'models/thing.mdl' for o in rep['over_budget']), text[-300:])
    r = row(rep, 'models/thing.mdl')
    check('.mdl header measured (verts, tris, frames, skin) and marked not cookable',
          r['result'] == 'not cookable' and r['reason'] == 'no cooker yet' and r['source']['tris'] == 5000
          and r['source']['verts'] == 900 and r['source']['frames'] == 3 and r['source']['skin_width'] == 1024
          and 'tris 5000 > 500' in r['over'], str(r))


def test_dry_run_and_first_run():
    print('[dry run, first run, failures, backups, rung folders, foreign files]')
    game = build_game('main')
    before = snapshot(game)
    code_dry, text = zc(game, '--dry-run')
    check('dry run writes nothing (no cooked file, manifest or report)', snapshot(game) == before)
    check('dry run prints what would happen', 'would cook models/soldier.iqm' in text and 'DRY RUN' in text
          and 'nothing was written' in text, text[:400])
    code_dry_all, _ = zc(game, '--dry-run', '--all', rung=None)
    check('dry run --all writes nothing either', snapshot(game) == before)

    code, text = zc(game)
    check('first run: exit 1 (two models fail)', code == 1 and code_dry == code, 'code %s dry %s' % (code, code_dry))
    rep, man = report(game), manifest(game)
    r0 = os.path.join(game, 'rung0')
    for rel in ('models/soldier.iqm', 'models/soldier.zsk', 'models/robot.iqm', 'models/robot.zsk',
                'models/soldier.png', 'textures/big.png', 'textures/huge.tga'):
        check('first run wrote rung0/%s and owns it' % rel, os.path.isfile(os.path.join(r0, rel)) and rel in man['files'])
    for rel in ('models/robot.png', 'textures/small.png', 'models/thing.mdl', 'sound/hit.wav', 'models/bad.iqm',
                'models/strict.iqm'):
        check('no cooked file for %s' % rel, not os.path.exists(os.path.join(r0, rel)))
    ok = True
    for name in ('soldier', 'robot'):
        m = zcook_iqm.read_iqm(open(os.path.join(r0, 'models', name + '.iqm'), 'rb').read())
        s = zcook_iqm.stats(m)
        ok &= s['triangles'] <= 500 and s['bones'] <= 20 and s['max_weights'] <= 1
    check('cooked real models fit rung 0 (tris, bones, weights)', ok)
    ok = True
    for rel, size in (('textures/big.png', (128, 85)), ('textures/huge.tga', (128, 9)), ('models/soldier.png', (128, 64))):
        ok &= zcook_tex.probe_size(os.path.join(r0, rel)) == size
    check('cooked textures have the rung 0 size', ok)
    entry = man['files']['models/soldier.iqm']
    src = open(os.path.join(game, 'models', 'soldier.iqm'), 'rb').read()
    out = open(os.path.join(r0, 'models', 'soldier.iqm'), 'rb').read()
    check('manifest: source path, size, sha256, cooker, options, output sha256',
          entry['source'] == 'models/soldier.iqm' and entry['source_size'] == len(src)
          and entry['source_sha256'] == hashlib.sha256(src).hexdigest() and entry['cooker'] == 'zcook_iqm'
          and entry['options']['tris'] == zcook_iqm.RUNGS[0]['tris'] and entry['sha256'] == hashlib.sha256(out).hexdigest()
          and [i['path'] for i in entry['inputs']] == ['models/soldier.iqm', 'models/soldier.zsk'])
    direct, zsk_direct, _ = zcook_iqm.cook(src, open(os.path.join(game, 'models', 'soldier.zsk'), encoding='utf-8',
                                                     newline='').read(), rung=0)
    check('cooked bytes equal the zcook_iqm API result (+ .zsk)', direct == out and zsk_direct.encode('utf-8') ==
          open(os.path.join(r0, 'models', 'soldier.zsk'), 'rb').read())
    bad, strict = row(rep, 'models/bad.iqm'), row(rep, 'models/strict.iqm')
    check('broken model reported FAILED with the cooker message', bad['result'] == 'FAILED' and 'not an IQM' in bad['reason'],
          str(bad))
    check('over-protected model reported FAILED (CookError: protected bones)', strict['result'] == 'FAILED'
          and 'CookError' in strict['reason'] and 'protected' in strict['reason'], str(strict))
    check('run continued after the failures (later assets cooked)',
          row(rep, 'textures/huge.tga')['result'] == 'cooked' and row(rep, 'textures/small.png')['result'] == 'ok')
    check('failures are in the over-budget list', {'models/bad.iqm', 'models/strict.iqm'} <=
          {o['path'] for o in rep['over_budget']})
    paths = [r['path'] for r in rep['assets']]
    check('backup folders skipped and printed', 'skipped models/yedek/' in text and 'skipped textures/Backup_2025/' in text
          and not any('yedek' in p or 'Backup' in p for p in paths), text[:300])
    check('rungN folders are never sources (top level and nested)', not any(p.startswith('rung') or '/rung' in p
                                                                           for p in paths)
          and 'skipped models/rung2/' in text and not os.path.exists(os.path.join(r0, 'models', 'zzz.iqm')))
    check('sound/*.wav listed (measured, not cookable)', row(rep, 'sound/hit.wav')['result'] == 'not cookable'
          and row(rep, 'sound/hit.wav')['source']['rate'] == 11025)
    check('foreign file with no source left alone and reported', 'rung0/textures/ghost.png' in rep['foreign_files']
          and snapshot(game)['rung0/textures/ghost.png'] == before['rung0/textures/ghost.png'])
    wide = row(rep, 'textures/wide.png')
    check('foreign file at a target path left alone, measured, reported', wide['result'] == 'foreign file, left alone'
          and wide['served'] == 'rung0/textures/wide.png' and wide['served_counts'] == {'width': 64, 'height': 64}
          and not wide['over']
          and snapshot(game)['rung0/textures/wide.png'] == before['rung0/textures/wide.png'], str(wide))
    check('report .txt written and printed', os.path.isfile(os.path.join(r0, 'zcook_report.txt'))
          and open(os.path.join(r0, 'zcook_report.txt'), encoding='utf-8').read() in text)
    check('report has limits, totals and generated field off', rep['limits']['tris'] == 500 and rep['totals']['failed'] == 2
          and 'generated' not in rep)
    return game


def test_incremental(game):
    print('[re-runs: no-op, touch, change, delete, shrink, .zsk removed, options changed]')
    r0 = os.path.join(game, 'rung0')
    snap = snapshot(game)
    code, text = zc(game)
    check('second run is a no-op (no file rewritten, same exit code)', snapshot(game) == snap and code == 1
          and 'rung 0, this run: 0 file(s) written' in text, changed(snap, snapshot(game)))

    os.utime(os.path.join(game, 'models', 'soldier.iqm'), None)
    snap = snapshot(game)
    zc(game)
    check('touching only the mtime of a source re-cooks nothing (hash based)',
          changed(snap, snapshot(game)) == [], changed(snap, snapshot(game)))

    sleep_tick()
    put_png(os.path.join(game, 'textures', 'big.png'), 300, 200, 9)
    snap = snapshot(game)
    zc(game)
    diff = changed(snap, snapshot(game))
    check('changing one source re-cooks only that file (+ manifest/report)',
          diff == ['rung0/.zcook.json', 'rung0/textures/big.png', 'rung0/zcook_report.json',
                   'rung0/zcook_report.txt'], diff)

    os.remove(os.path.join(game, 'textures', 'huge.tga'))
    zc(game)
    check('deleting a source removes its cooked file and manifest entry',
          not os.path.exists(os.path.join(r0, 'textures', 'huge.tga'))
          and 'textures/huge.tga' not in manifest(game)['files'])

    put_png(os.path.join(game, 'textures', 'big.png'), 100, 60, 3)
    zc(game)
    check('a source shrunk within the limit loses its cooked file',
          not os.path.exists(os.path.join(r0, 'textures', 'big.png')) and row(report(game), 'textures/big.png')['result'] == 'ok')

    os.remove(os.path.join(game, 'models', 'robot.zsk'))
    snap = snapshot(game)
    zc(game)
    diff = changed(snap, snapshot(game))
    check('.zsk source removed: model re-cooked, its cooked .zsk removed',
          'rung0/models/robot.zsk' in diff and not os.path.exists(os.path.join(r0, 'models', 'robot.zsk'))
          and 'models/robot.zsk' not in manifest(game)['files']
          and [i['path'] for i in manifest(game)['files']['models/robot.iqm']['inputs']] == ['models/robot.iqm'], diff)

    old = dict(zcook_iqm.RUNGS[0])
    try:
        zcook_iqm.RUNGS[0]['tris'] = 450
        snap = snapshot(game)
        zc(game)
        diff = changed(snap, snapshot(game))
        s = zcook_iqm.stats(zcook_iqm.read_iqm(open(os.path.join(r0, 'models', 'soldier.iqm'), 'rb').read()))
        check('budget table changed: affected model re-cooked from the cooker table',
              'rung0/models/soldier.iqm' in diff and s['triangles'] <= 450
              and manifest(game)['files']['models/soldier.iqm']['options']['tris'] == 450, diff)
        check('options changed but same bytes (robot): file not rewritten', 'rung0/models/robot.iqm' not in diff
              and manifest(game)['files']['models/robot.iqm']['options']['tris'] == 450)
    finally:
        zcook_iqm.RUNGS[0].clear()
        zcook_iqm.RUNGS[0].update(old)
    zc(game)


def test_hand_edits(game):
    print('[hand-edited outputs, --force, foreign files with --force]')
    r0 = os.path.join(game, 'rung0')
    target = os.path.join(r0, 'models', 'soldier.iqm')
    good = open(target, 'rb').read()
    with open(target, 'ab') as f:
        f.write(b'hand edit')
    edited = open(target, 'rb').read()
    code, text = zc(game)
    r = row(report(game), 'models/soldier.iqm')
    check('hand-edited output not overwritten without --force', open(target, 'rb').read() == edited)
    check('hand edit reported FAILED, asks for --force, exit 1', r['result'] == 'FAILED' and 'modified by hand' in r['reason']
          and '--force' in r['reason'] and code == 1, str(r))
    check('manifest still owns the file with the cooked hash',
          manifest(game)['files']['models/soldier.iqm']['sha256'] == hashlib.sha256(good).hexdigest())
    foreign = snapshot(game)['rung0/textures/ghost.png']
    zc(game, '--force')
    check('--force re-cooks the hand-edited output', open(target, 'rb').read() == good)
    check('--force never touches foreign files', snapshot(game)['rung0/textures/ghost.png'] == foreign
          and os.path.exists(os.path.join(r0, 'textures', 'wide.png')))

    stale = os.path.join(r0, 'models', 'soldier.png')
    with open(stale, 'ab') as f:
        f.write(b'x')
    os.remove(os.path.join(game, 'models', 'soldier.png'))
    code, _ = zc(game)
    check('stale but hand-edited output is not removed without --force, exit 1',
          os.path.exists(stale) and code == 1 and any('modified by hand' in p for p in report(game)['problems']))
    zc(game, '--force')
    check('--force removes the stale hand-edited output', not os.path.exists(stale))

    rpt = os.path.join(r0, 'zcook_report.txt')
    with open(rpt, 'a', encoding='utf-8') as f:
        f.write('my notes\n')
    zc(game)
    check('hand-edited report is not overwritten', open(rpt, encoding='utf-8').read().endswith('my notes\n'))
    zc(game, '--force')
    check('--force rewrites the report', not open(rpt, encoding='utf-8').read().endswith('my notes\n'))


def test_dedup():
    print('[fallback chain: no duplicate when a fresh higher rung file fits]')
    game = build_game('dedup', full=False)
    zc(game, rung='1')
    zc(game, rung='0')
    r = row(report(game), 'textures/big.png')
    check('rung 1 file fits rung 0: no rung0 duplicate', not os.path.exists(os.path.join(game, 'rung0', 'textures', 'big.png'))
          and r['result'] == 'ok' and r['served'] == 'rung1/textures/big.png', str(r))
    check('models are still cooked for rung 0 (rung 1 model does not fit)',
          os.path.exists(os.path.join(game, 'rung0', 'models', 'soldier.iqm')))

    put_png(os.path.join(game, 'textures', 'big.png'), 300, 200, 7)        # rung 1 is now stale
    zc(game, rung='0')
    check('stale rung 1 file is not used: rung 0 cooks its own',
          os.path.exists(os.path.join(game, 'rung0', 'textures', 'big.png')))
    zc(game, rung='1')
    zc(game, rung='0')
    check('once rung 1 is fresh again the rung 0 duplicate is removed',
          not os.path.exists(os.path.join(game, 'rung0', 'textures', 'big.png')))

    put_png(os.path.join(game, 'rung1', 'textures', 'small.png'), 300, 300)  # foreign, first in the chain
    put_png(os.path.join(game, 'textures', 'small.png'), 200, 200, 2)
    zc(game, rung='0')
    check('a foreign rung 1 file in the chain is not trusted: rung 0 cooks its own',
          os.path.exists(os.path.join(game, 'rung0', 'textures', 'small.png'))
          and os.path.getsize(os.path.join(game, 'rung1', 'textures', 'small.png')) > 0)

    game2 = build_game('dedup_all', full=False)
    before = snapshot(game2)
    code, text = zc(game2, '--all', '--dry-run', rung=None)
    check('dry run --all predicts the dedup', snapshot(game2) == before and 'would cook textures/big.png' in text
          and text.count('would cook textures/big.png') == 1, text[-600:])
    zc(game2, '--all', rung=None)
    check('--all: textures cooked once (rung 1), rung 0 falls back to it',
          os.path.exists(os.path.join(game2, 'rung1', 'textures', 'big.png'))
          and not os.path.exists(os.path.join(game2, 'rung0', 'textures', 'big.png'))
          and not os.path.exists(os.path.join(game2, 'rung2', 'textures', 'big.png'))
          and os.path.exists(os.path.join(game2, 'rung2', 'textures', 'huge.tga')))


def test_determinism():
    print('[determinism]')
    a, b = build_game('det_a'), build_game('det_b')
    outs = []
    for game, seed in ((a, '1'), (b, '2')):
        env = dict(os.environ, PYTHONHASHSEED=seed)
        p = subprocess.run([sys.executable, os.path.join(HERE, 'zcook.py'), '--game-dir', game, '--all', '--no-timestamp'],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, universal_newlines=True)
        outs.append(p)
    check('CLI exit code 1 (failing models) from a subprocess', outs[0].returncode == outs[1].returncode == 1)
    check('two copies, different hash seeds: byte-identical rung folders, manifests and reports',
          rung_tree(a) == rung_tree(b) and len(rung_tree(a)) > 20, changed(rung_tree(a), rung_tree(b)))
    check('stdout identical too', outs[0].stdout.replace(a, '') == outs[1].stdout.replace(b, ''))

    # incremental history gives the same result as a fresh run on the same sources
    put_png(os.path.join(a, 'textures', 'big.png'), 260, 260, 5)
    zc(a, '--all', rung=None)
    c = build_game('det_c')
    put_png(os.path.join(c, 'textures', 'big.png'), 260, 260, 5)
    zc(c, '--all', rung=None)
    check('incremental re-cook == fresh cook (outputs, manifests, reports)', rung_tree(a) == rung_tree(c),
          changed(rung_tree(a), rung_tree(c)))
    code, _ = run('--game-dir', c, '--rung', '3')
    rep = report(c, 3)
    check('without --no-timestamp the report carries one generated field', 'generated' in rep
          and 'generated' not in json.dumps(manifest(c, 3)))
    snap = snapshot(c)
    sleep_tick()
    run('--game-dir', c, '--rung', '3')
    check('with timestamps a no-op run still rewrites nothing (reports keep their time)',
          changed(snap, snapshot(c)) == [], changed(snap, snapshot(c)))


# ------------------------------------------------------------------ round 2

class NtfsFS(zcook.FileSystem):
    """NTFS-like lookups below `anchor`: case-insensitive, case-preserving (a new file keeps the
    spelling it was created with; replacing an existing one keeps the existing spelling)."""

    def __init__(self, anchor):
        self.anchor = os.path.abspath(anchor)

    def resolve(self, path):
        path = os.path.abspath(path)
        if not path.startswith(self.anchor + os.sep):
            return path
        cur = self.anchor
        for part in path[len(self.anchor) + 1:].split(os.sep):
            cand = os.path.join(cur, part)
            if not os.path.lexists(cand) and os.path.isdir(cur):
                for n in sorted(os.listdir(cur)):
                    if n.casefold() == part.casefold():
                        cand = os.path.join(cur, n)
                        break
            cur = cand
        return cur


class Crash(BaseException):
    """Simulated kill: not an Exception, so no handler in zcook can catch it."""


class CrashFS(zcook.FileSystem):
    def __init__(self, at):
        self.at, self.count = at, 0

    def _tick(self):
        self.count += 1
        if self.count == self.at:
            raise Crash()

    def create_excl(self, path, data):
        self._tick()
        super().create_excl(path, data)

    def replace(self, src, dst):
        self._tick()
        super().replace(src, dst)

    def remove(self, path):
        self._tick()
        super().remove(path)

    def mkdir(self, path):
        self._tick()
        super().mkdir(path)

    def rmdir(self, path):
        self._tick()
        super().rmdir(path)


class FailFS(zcook.FileSystem):
    """PermissionError (what Windows gives for a read-only or open file) on one target."""

    def __init__(self, target, op='replace'):
        self.target, self.op = target, op

    def _hit(self, path):
        return path.replace(os.sep, '/').endswith(self.target)

    def replace(self, src, dst):
        if self.op == 'replace' and self._hit(dst):
            raise PermissionError(13, 'Access is denied (simulated)', dst)
        super().replace(src, dst)

    def remove(self, path):
        if self.op == 'remove' and self._hit(path):
            raise PermissionError(13, 'Access is denied (simulated)', path)
        super().remove(path)


@contextlib.contextmanager
def using_fs(fs):
    old = zcook.FS_IMPL
    zcook.FS_IMPL = fs
    try:
        yield fs
    finally:
        zcook.FS_IMPL = old


def tree_hashes(root):
    out = {}
    for folder, _d, names in os.walk(root):
        for n in names:
            p = os.path.join(folder, n)
            out[os.path.relpath(p, root)] = hashlib.sha256(open(p, 'rb').read()).hexdigest() if not os.path.islink(p) \
                else 'link:' + os.readlink(p)
    return out


def tmp_leftovers(game):
    return [k for k in snapshot(game) if k.endswith(zcook.TMP_SUFFIX)]


def small_game(name):
    game = os.path.join(TMP, name)
    copy_real(game, 'robot')
    copy_real(game, 'soldier')
    put_png(os.path.join(game, 'textures', 'big.png'), 300, 200)
    put_tga(os.path.join(game, 'textures', 'huge.tga'), 600, 40, 1)
    return game


def can_symlink():
    probe = os.path.join(TMP, 'symlink_probe')
    try:
        os.symlink(TMP, probe)
    except (OSError, NotImplementedError, AttributeError):
        return False
    os.remove(probe)
    return True


def test_junctions():
    """Windows without symlink rights: a directory junction needs no privilege, so it is the real risk there."""
    print('[junctions (Windows): nothing outside DIR/rungR is ever written]')
    try:
        import _winapi
    except ImportError:
        print('  skip: not Windows')
        return
    outside = os.path.join(TMP, 'outside_j')
    put_png(os.path.join(outside, 'models', 'victim.png'), 300, 300, 1)
    game = small_game('junction_a')
    guard_src = tree_hashes(os.path.join(game, 'models'))
    guard_out = tree_hashes(outside)
    os.makedirs(os.path.join(game, 'rung0'))
    _winapi.CreateJunction(os.path.join(game, 'models'), os.path.join(game, 'rung0', 'models'))
    os.makedirs(os.path.join(game, 'rung1'))
    _winapi.CreateJunction(os.path.join(outside, 'models'), os.path.join(game, 'rung1', 'models'))
    rc = run('--game-dir', game, '--all', '--no-timestamp')[0]
    check('junction rung0/models -> models: the sources are untouched',
          tree_hashes(os.path.join(game, 'models')) == guard_src, 'rc %s' % rc)
    check('junction rung1/models -> outside DIR: nothing outside DIR changed', tree_hashes(outside) == guard_out)
    check('a junctioned rung folder makes the run report a failure', rc != 0, 'rc %s' % rc)


def test_links():
    print('[links and junctions: nothing outside DIR/rungR is ever written]')
    if not can_symlink():
        print('  skip: this account may not create symbolic links (Windows without the privilege); see the junction test')
        return
    outside = os.path.join(TMP, 'outside')
    put_png(os.path.join(outside, 'victim.png'), 300, 300, 1)
    put(os.path.join(outside, 'victim2.tga'), b'do not touch')
    guard = tree_hashes(outside)

    game = small_game('link_a')
    os.makedirs(os.path.join(game, 'rung0'))
    os.symlink(os.path.join('..', 'models'), os.path.join(game, 'rung0', 'models'))
    sources = tree_hashes(os.path.join(game, 'models'))
    code, text = zc(game)
    rep = report(game)
    check('rung0/models -> ../models: sources untouched', tree_hashes(os.path.join(game, 'models')) == sources)
    check('... the models are FAILED (unsafe path), textures still cooked, exit 1',
          row(rep, 'models/soldier.iqm')['result'] == 'FAILED' and 'unsafe path' in row(rep, 'models/soldier.iqm')['reason']
          and row(rep, 'textures/big.png')['result'] == 'cooked' and code == 1, text[-500:])
    check('... the link is reported, never followed', 'rung0/models' in rep['foreign_files'])

    game = small_game('link_b')
    os.makedirs(os.path.join(game, 'rung1'))
    os.symlink(outside, os.path.join(game, 'rung1', 'models'))
    code, _ = zc(game, rung='1')
    check('rung1/models -> outside: nothing outside written, exit 1', tree_hashes(outside) == guard and code == 1)

    game = small_game('link_c')
    os.symlink(outside, os.path.join(game, 'rung0'))
    code, text = zc(game)
    check('rung0 itself a link: nothing written through it, exit 1', tree_hashes(outside) == guard and code == 1
          and 'symlink' in text, text[-300:])

    game = small_game('link_d')
    os.makedirs(os.path.join(game, 'rung0', 'textures'))
    os.symlink(os.path.join(outside, 'victim.png'), os.path.join(game, 'rung0', 'textures', 'big.png'))
    os.symlink(os.path.join(outside, 'victim2.tga'), os.path.join(game, 'rung0', 'textures', 'huge.tga' + zcook.TMP_SUFFIX))
    code, _ = zc(game)
    rep = report(game)
    check('file link at a target and a planted temp link: targets outside untouched', tree_hashes(outside) == guard)
    check('... the linked target is foreign, not checked, exit 1', row(rep, 'textures/big.png')['result'] ==
          'foreign file, left alone' and any('could not be checked' in o for o in row(rep, 'textures/big.png')['over'])
          and code == 1, str(row(rep, 'textures/big.png')))
    check('... the planted temp link is gone, huge.tga cooked normally',
          not os.path.lexists(os.path.join(game, 'rung0', 'textures', 'huge.tga' + zcook.TMP_SUFFIX))
          and zcook_tex.probe_size(os.path.join(game, 'rung0', 'textures', 'huge.tga')) == (128, 9))

    game = small_game('link_e')
    os.symlink(os.path.join(outside, 'victim.png'), os.path.join(game, 'textures', 'ext.png'))
    put_png(os.path.join(game, 'rung1', 'textures', 'x.png'), 300, 300)
    os.symlink(os.path.join('..', 'rung1', 'textures', 'x.png'), os.path.join(game, 'textures', 'evil.png'))
    code, _ = zc(game)
    rep = report(game)
    check('a source resolving outside DIR is refused (FAILED, unsafe source)',
          row(rep, 'textures/ext.png')['result'] == 'FAILED' and 'outside' in row(rep, 'textures/ext.png')['reason'])
    check('a source resolving into a rung folder is refused',
          row(rep, 'textures/evil.png')['result'] == 'FAILED' and 'rung folder' in row(rep, 'textures/evil.png')['reason']
          and not os.path.exists(os.path.join(game, 'rung0', 'textures', 'evil.png')))
    check('outside folder unchanged after all link cases', tree_hashes(outside) == guard)


def test_write_errors():
    print('[write / replace / remove errors: FAILED, temp cleaned, run continues; .iqm/.zsk pair rolled back]')
    game = small_game('err_a')
    with using_fs(FailFS('rung0/models/soldier.zsk')):
        code, text = zc(game, '--all', rung=None)
    rep = report(game)
    r = row(rep, 'models/soldier.iqm')
    check('PermissionError on the .zsk: asset FAILED with the error, exit 1, no traceback',
          r['result'] == 'FAILED' and 'Access is denied' in r['reason'] and code == 1 and 'Traceback' not in text, text[-400:])
    check('... the cooked .iqm was rolled back (plain pair served)',
          not os.path.exists(os.path.join(game, 'rung0', 'models', 'soldier.iqm'))
          and not os.path.exists(os.path.join(game, 'rung0', 'models', 'soldier.zsk'))
          and r['served'] == 'rung1/models/soldier.iqm' and any('frame step' in o for o in r['over']), str(r))
    check('... no temp file left, other assets and rungs done', tmp_leftovers(game) == []
          and row(rep, 'models/robot.iqm')['result'] == 'cooked'
          and os.path.exists(os.path.join(game, 'rung1', 'models', 'soldier.iqm')))
    zc(game, '--all', rung=None)
    ref = small_game('err_ref')
    zc(ref, '--all', rung=None)
    check('next run without the error converges to the normal tree', rung_tree(game) == rung_tree(ref),
          changed(rung_tree(game), rung_tree(ref)))

    with open(os.path.join(game, 'models', 'soldier.zsk'), 'a', encoding='utf-8') as f:
        f.write('// edited\n')
    with using_fs(FailFS('rung0/models/soldier.zsk')):
        code, _ = zc(game)
    check('re-cook with a failing .zsk: old cooked pair removed too (no mixed pair)',
          not os.path.exists(os.path.join(game, 'rung0', 'models', 'soldier.iqm'))
          and not os.path.exists(os.path.join(game, 'rung0', 'models', 'soldier.zsk')) and code == 1)

    os.remove(os.path.join(game, 'textures', 'huge.tga'))
    with using_fs(FailFS('rung1/textures/huge.tga', op='remove')):
        code, text = zc(game, rung='1')
    check('remove fails: reported, file kept and still owned, exit 1',
          code == 1 and os.path.exists(os.path.join(game, 'rung1', 'textures', 'huge.tga'))
          and 'textures/huge.tga' in manifest(game, 1)['files'] and 'could not remove' in text, text[-300:])
    zc(game, rung='1')
    check('... removed on the next run', not os.path.exists(os.path.join(game, 'rung1', 'textures', 'huge.tga')))

    put(os.path.join(game, 'rung0', 'models', 'robot.iqm' + zcook.TMP_SUFFIX), b'half written')
    with using_fs(FailFS('rung0/.zcook.json')):
        code, text = zc(game, '--force')
    check('manifest cannot be saved: no traceback, exit 1, nothing new left unowned', code == 1 and 'Traceback' not in text
          and all(k in manifest(game)['files'] for k in rung_files(game, 0)),
          '%s %s %s' % (code, rung_files(game, 0), list(manifest(game)['files'])))


def rung_files(game, rung):
    root = os.path.join(game, 'rung%d' % rung)
    files, _links = zcook.walk_rung(zcook.FileSystem(), root)
    return [f for f in files if f not in zcook.TOOL_FILES and not f.endswith(zcook.TMP_SUFFIX)]


def test_manifest_validation():
    print('[manifest validation: untrusted manifest -> exit 2, nothing written or removed]')
    game = small_game('man')
    zc(game)
    good = open(os.path.join(game, 'rung0', '.zcook.json'), 'rb').read()
    key = 'textures/big.png'
    cases = {
        'reports is a list': lambda m: m.__setitem__('reports', []),
        'entry without size': lambda m: m['files'][key].pop('size'),
        'entry without source': lambda m: m['files'][key].pop('source'),
        'size is a string': lambda m: m['files'][key].__setitem__('size', '12'),
        'inputs missing': lambda m: m['files'][key].pop('inputs'),
        'pending not a bool': lambda m: m['files'][key].__setitem__('pending', 'yes'),
        'sha256 not hex': lambda m: m['files'][key].__setitem__('sha256', 'xyz'),
        'files is a list': lambda m: m.__setitem__('files', []),
        'keys differ only in case': lambda m: m['files'].__setitem__('textures/BIG.png', dict(m['files'][key])),
    }
    os.remove(os.path.join(game, 'textures', 'huge.tga'))       # a removal would happen if trusted
    for name, mutate in sorted(cases.items()):
        man = json.loads(good.decode('ascii'))
        mutate(man)
        put(os.path.join(game, 'rung0', '.zcook.json'), json.dumps(man).encode('ascii'))
        before = snapshot(game)
        code, text = zc(game)
        check('manifest %s: exit 2, nothing written/removed, clear message' % name,
              code == 2 and snapshot(game) == before and 'untrusted' in text, text[-200:])
    put(os.path.join(game, 'rung0', '.zcook.json'), good)


def test_case():
    print('[case: names that differ only in case]')
    for mode in ('posix', 'ntfs'):
        game = small_game('case_%s' % mode)
        fs = NtfsFS(game) if mode == 'ntfs' else zcook.FileSystem()
        foreign = os.path.join(game, 'rung1', 'models', 'Soldier.png')
        put_png(foreign, 40, 40, 8)
        data = open(foreign, 'rb').read()
        with using_fs(fs):
            code, _ = zc(game, rung='1')
        rep = report(game, 1)
        check('%s: case-only collision with a foreign file: left alone, reported' % mode,
              open(foreign, 'rb').read() == data and os.listdir(os.path.dirname(foreign)).count('soldier.png') == 0
              and row(rep, 'models/soldier.png')['result'] == 'foreign file, left alone'
              and 'rung1/models/Soldier.png' in rep['foreign_files'], str(row(rep, 'models/soldier.png')))

        src = os.path.join(game, 'textures', 'Big.png')
        os.rename(os.path.join(game, 'textures', 'big.png'), src)
        with using_fs(fs):
            zc(game, rung='1')
        os.rename(src, os.path.join(game, 'textures', 'big.png'))   # case-only rename of the source
        with using_fs(fs):
            code, _ = zc(game, rung='1')
        names = sorted(os.listdir(os.path.join(game, 'rung1', 'textures')))
        keys = sorted(k for k in manifest(game, 1)['files'] if k.casefold() == 'textures/big.png')
        check('%s: case-only rename of a source keeps exactly one cooked file, owned under the new name' % mode,
              [n for n in names if n.casefold() == 'big.png'] == ['big.png'] and keys == ['textures/big.png']
              and zcook_tex.probe_size(os.path.join(game, 'rung1', 'textures', 'big.png')) == (128, 85), str(names))
        with using_fs(fs):
            snap = snapshot(game)
            zc(game, rung='1')
        check('%s: and the next run is a no-op' % mode, changed(snap, snapshot(game)) == [])

    game = small_game('case_dup')
    put_png(os.path.join(game, 'textures', 'Dup.png'), 300, 300, 1)
    put_png(os.path.join(game, 'textures', 'dup.png'), 300, 300, 2)
    if len([n for n in os.listdir(os.path.join(game, 'textures')) if n.casefold() == 'dup.png']) < 2:
        print('  skip: case-insensitive file system (Windows); two sources differing only in case cannot exist here')
        return
    zc(game)
    r = row(report(game), 'textures/dup.png')
    check('two sources differing only in case: the second is FAILED (one file on Windows)',
          r['result'] == 'FAILED' and 'only in case' in r['reason'] and row(report(game), 'textures/Dup.png')['result']
          == 'cooked', str(r))


def test_frame_step():
    print('[frame step is part of the rung budget]')
    game = os.path.join(TMP, 'fstep')
    copy_real(game, 'robot')
    src = open(os.path.join(game, 'models', 'robot.iqm'), 'rb').read()
    onew, _z, _i = zcook_iqm.cook(src, None, max_weights=1)
    put(os.path.join(game, 'models', 'onew.iqm'), onew)
    m = zcook_iqm.read_iqm(onew)
    m.anims, m.frames, m.bounds = [], [], None
    put(os.path.join(game, 'models', 'static.iqm'), zcook_iqm.write_iqm(m))
    code, text = zc(game, '--all', rung=None)
    r0 = report(game, 0)
    s = zcook_iqm.stats(zcook_iqm.read_iqm(open(os.path.join(game, 'rung0', 'models', 'onew.iqm'), 'rb').read()))
    check('animated iqm within tris/bones/weights still gets a rung 0 file with frame step 2',
          row(r0, 'models/onew.iqm')['result'] == 'cooked' and s['frames'] == 22 and code == 0, text[-300:])
    check('... but no rung 1 file (frame step 1 there)', not os.path.exists(os.path.join(game, 'rung1', 'models', 'onew.iqm')))
    check('static iqm (no animation) within limits: no file', not os.path.exists(
        os.path.join(game, 'rung0', 'models', 'static.iqm')) and row(r0, 'models/static.iqm')['result'] == 'ok')
    check('report limits line names the frame step', 'frame step 2 (an animated model fits only when cooked with it)'
          in open(os.path.join(game, 'rung0', 'zcook_report.txt'), encoding='utf-8').read())

    saved = {r: dict(v) for r, v in zcook_iqm.RUNGS.items()}
    try:
        game = os.path.join(TMP, 'fstep_dedup')
        copy_real(game, 'robot')
        zcook_iqm.RUNGS[1].update(weights=1)                   # rung 1 file fits rung 0's sizes ...
        zc(game, '--all', rung=None)
        check('higher-rung iqm with other cooker options (frame step) is not reused',
              os.path.exists(os.path.join(game, 'rung1', 'models', 'robot.iqm'))
              and os.path.exists(os.path.join(game, 'rung0', 'models', 'robot.iqm')))
        zcook_iqm.RUNGS[1].update(saved[0])                    # ... now exactly rung 0's options
        zc(game, '--all', rung=None)
        r = row(report(game, 0), 'models/robot.iqm')
        check('identical options: rung 0 reuses the rung 1 pair, its own copy is removed',
              not os.path.exists(os.path.join(game, 'rung0', 'models', 'robot.iqm'))
              and not os.path.exists(os.path.join(game, 'rung0', 'models', 'robot.zsk'))
              and r['served'] == 'rung1/models/robot.iqm' and not r['over'], str(r))
    finally:
        for r, v in saved.items():
            zcook_iqm.RUNGS[r].clear()
            zcook_iqm.RUNGS[r].update(v)


def test_served_chain():
    print('[the file the engine really serves is what is checked]')
    game = small_game('chain')
    code, _ = zc(game, '--all', rung=None)
    check('clean: exit 0', code == 0)
    foreign = os.path.join(game, 'rung1', 'models', 'robot.png')
    put_png(foreign, 256, 256, 3)
    code, _ = zc(game)
    r = row(report(game), 'models/robot.png')
    check('foreign 256x256 rung1 file over a fitting source: OVER on rung 0, names the served file, exit 1',
          code == 1 and r['served'] == 'rung1/models/robot.png' and 'side 256 > 128' in r['over'], str(r))
    os.remove(foreign)

    put_png(os.path.join(game, 'textures', 'six.png'), 600, 600, 4)
    zc(game, rung='2')
    put_png(os.path.join(game, 'textures', 'six.png'), 100, 100, 4)   # rung 2 now stale, rung 2 not re-run
    code, _ = zc(game)
    r = row(report(game), 'textures/six.png')
    check('stale higher-rung file that violates rung 0: OVER, exit 1',
          code == 1 and r['served'] == 'rung2/textures/six.png' and 'side 512 > 128' in r['over'], str(r))
    zc(game, '--all', rung=None)
    code, _ = zc(game)
    check('after rung 2 is re-run the plain file is served again: exit 0', code == 0
          and row(report(game), 'textures/six.png')['served'] == 'plain')


def pair_consistent(game):
    """Finalised (non-pending) .iqm entries always come with a finalised .zsk from the same cook."""
    for r in range(4):
        path = os.path.join(game, 'rung%d' % r, '.zcook.json')
        if not os.path.exists(path):
            continue
        files = json.load(open(path))['files']
        for rel, e in files.items():
            if rel.endswith('.iqm') and len(e['inputs']) == 2 and not e.get('pending'):
                z = files.get(rel[:-4] + '.zsk')
                if not z or z.get('pending') or z['inputs'] != e['inputs'] or z['options'] != e['options']:
                    return False
                for out in (rel, rel[:-4] + '.zsk'):
                    p = os.path.join(game, 'rung%d' % r, out)
                    if not os.path.exists(p) or hashlib.sha256(open(p, 'rb').read()).hexdigest() != files[out]['sha256']:
                        return False
    return True


def test_interrupt():
    print('[interrupted runs: a kill before every write / replace / remove / mkdir]')
    template = os.path.join(TMP, 'int_tpl')
    copy_real(template, 'robot')
    put_png(os.path.join(template, 'textures', 'big.png'), 300, 200)
    put_png(os.path.join(template, 'textures', 'gone.png'), 300, 300, 2)
    later = os.path.join(TMP, 'int_tpl_b')                  # a re-cook: changed .zsk, changed and removed texture
    shutil.copytree(template, later)
    zc(later, '--all', rung=None)
    with open(os.path.join(later, 'models', 'robot.zsk'), 'a', encoding='utf-8') as f:
        f.write('// tweak\n')
    put_png(os.path.join(later, 'textures', 'big.png'), 310, 200, 6)
    os.remove(os.path.join(later, 'textures', 'gone.png'))
    for label, tpl in (('first run', template), ('re-cook', later)):
        ref = os.path.join(TMP, 'int_ref')
        shutil.rmtree(ref, ignore_errors=True)
        shutil.copytree(tpl, ref)
        counter = CrashFS(0)
        with using_fs(counter):
            zc(ref, '--all', rung=None)
        steps, want = counter.count, rung_tree(ref)
        bad_converge, bad_claim, bad_pair = [], [], []
        for n in range(1, steps + 1):
            game = os.path.join(TMP, 'int_run')
            shutil.rmtree(game, ignore_errors=True)
            shutil.copytree(tpl, game)
            try:
                with using_fs(CrashFS(n)):
                    zc(game, '--all', rung=None)
            except Crash:
                pass
            for r in range(4):
                path = os.path.join(game, 'rung%d' % r, '.zcook.json')
                claimed = set(json.load(open(path))['files']) if os.path.exists(path) else set()
                if any(f not in claimed for f in rung_files(game, r)):
                    bad_claim.append(n)
            if not pair_consistent(game):
                bad_pair.append(n)
            zc(game, '--all', rung=None)
            if rung_tree(game) != want or tmp_leftovers(game) or not pair_consistent(game):
                bad_converge.append(n)
        check('%s: %d kill points, the next run converges to the uninterrupted tree' % (label, steps),
              not bad_converge and steps > 20, bad_converge)
        check('%s: after a kill every file in a rung folder is claimed by its manifest (no orphan)' % label,
              not bad_claim, bad_claim)
        check('%s: after a kill a finalised .iqm always has its finalised cooked .zsk' % label, not bad_pair, bad_pair)


def main():
    t0 = time.time()
    try:
        test_usage()
        game = test_dry_run_and_first_run()
        test_incremental(game)
        test_hand_edits(game)
        test_dedup()
        test_determinism()
        test_links()
        test_junctions()
        test_write_errors()
        test_manifest_validation()
        test_case()
        test_frame_step()
        test_served_chain()
        test_interrupt()
    finally:
        shutil.rmtree(TMP, ignore_errors=True)
    print('%d checks passed, %d failed (%.1fs)' % (passed, failed, time.time() - t0))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
