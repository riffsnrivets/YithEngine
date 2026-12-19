#!/usr/bin/env python3
"""Zero Engine game-folder cooker: cooks every asset over a rung's budget into DIR/rungR/.

  zcook.py --game-dir DIR --rung R  [--dry-run] [--force] [--no-timestamp]
  zcook.py --game-dir DIR --all     (rungs 3, 2, 1, 0 in that order)

Walks DIR/models, DIR/textures, DIR/progs (and DIR/sound, listed only).  .iqm (+ .zsk) go
through zcook_iqm, .png/.tga through zcook_tex (imported, budgets come from their tables);
.mdl/.spr/.pcx/.wav are measured and listed, there is no cooker for them yet.  Every file the
tool writes is recorded in DIR/rungR/.zcook.json; files it did not write are never touched,
and nothing outside DIR/rungR is ever written (links and junctions are refused).
Report: DIR/rungR/zcook_report.txt and .json, checked against the file the engine would
really serve (rungR, rungR+1 .. rung3, plain).  Exit 0 = everything cookable is within the
budget, 1 = something is still over budget or failed, 2 = usage error or untrusted manifest.

Python 3 standard library only.  GPL-2.0-or-later, Zero Engine project, 2026.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import stat
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import zcook_iqm  # noqa: E402
import zcook_tex  # noqa: E402

# One source of truth: the budgets live in the two cookers (and ztiers in Quake/zero_quality.c).
RUNGS = sorted(zcook_iqm.RUNGS)
if RUNGS != sorted(zcook_tex.RUNG_MAX_SIDE):
    raise SystemExit('zcook: zcook_iqm.RUNGS and zcook_tex.RUNG_MAX_SIDE disagree on the rungs')
TOP_RUNG = max(RUNGS)
RUNG_LABEL = {0: 'PS1 / Saturn', 1: 'N64', 2: 'PS2', 3: 'PS3 / 360'}

SCAN_DIRS = ('models', 'textures', 'progs', 'sound')    # sound/: .wav is listed only
COOKERS = {'.iqm': 'zcook_iqm', '.png': 'zcook_tex', '.tga': 'zcook_tex'}
MEASURED = ('.mdl', '.spr', '.pcx', '.wav')
MANIFEST = '.zcook.json'
REPORT_TXT, REPORT_JSON = 'zcook_report.txt', 'zcook_report.json'
TOOL_FILES = (MANIFEST, REPORT_TXT, REPORT_JSON)
TOOL_FILES_CF = tuple(t.casefold() for t in TOOL_FILES)
TMP_SUFFIX = '.zcook-tmp'           # reserved: a leftover of an interrupted zcook run
RUNG_DIR_RE = re.compile(r'rung[0-9]+$', re.IGNORECASE)
BACKUP_PREFIXES = ('yedek', 'backup')
HEX64 = re.compile(r'[0-9a-f]{64}$')
COOK_ERRORS = (zcook_iqm.CookError, zcook_tex.FormatError, OSError, struct.error, ValueError,
               UnicodeDecodeError, IndexError, KeyError, ZeroDivisionError)


class UsageError(Exception):
    """Bad command line or a state the tool refuses to work on (exit code 2)."""


class UnsafePath(OSError):
    """A write, replace or remove would go through a link / junction or leave DIR/rungR."""


def limits(rung):
    b = zcook_iqm.RUNGS[rung]
    return {'tris': b['tris'], 'bones': b['bones'], 'weights': b['weights'], 'frame_step': b['frame_step'],
            'max_side': zcook_tex.RUNG_MAX_SIDE[rung], 'colors': zcook_tex.RUNG_COLORS.get(rung)}


def cook_options(cooker, rung):
    """Exactly what the cooker is called with; two rungs with equal options make equal files."""
    lim = limits(rung)
    if cooker == 'zcook_iqm':
        return {'tris': lim['tris'], 'bones': lim['bones'], 'weights': lim['weights'],
                'frame_step': lim['frame_step'], 'drop_zsk': []}
    return {'max_side': lim['max_side'], 'colors': lim['colors'], 'dither': 'none', 'pow2': False, 'rle': False}


def kind_limits(kind, rung):
    lim = limits(rung)
    if kind == 'iqm':
        return {'tris': lim['tris'], 'bones': lim['bones'], 'weights': lim['weights'], 'frame_step': lim['frame_step']}
    if kind == 'mdl':
        return {'tris': lim['tris'], 'max_side': lim['max_side']}
    if kind in ('png', 'tga', 'pcx', 'spr'):
        return {'max_side': lim['max_side']}
    return {}


def animated(counts):
    return bool(counts) and counts.get('sequences', 0) > 0 and counts.get('frames', 0) > 0


def violations(kind, counts, rung):
    """Size breaches as short strings ([] = fits); the frame step rule is checked by the caller."""
    lim, out = kind_limits(kind, rung), []
    for key in ('tris', 'bones', 'weights'):
        if key in lim and counts.get(key, 0) > lim[key]:
            out.append('%s %d > %d' % (key, counts[key], lim[key]))
    if 'max_side' in lim:
        if kind == 'mdl':
            side = max(counts.get('skin_width', 0), counts.get('skin_height', 0))
        else:
            side = max(counts.get('width', 0), counts.get('height', 0))
        if side > lim['max_side']:
            out.append('side %d > %d' % (side, lim['max_side']))
    return out


def source_violations(kind, counts, rung):
    out = violations(kind, counts, rung)
    step = limits(rung)['frame_step']
    if kind == 'iqm' and step > 1 and animated(counts):
        out.append('frame step %d not applied' % step)
    return out


# ------------------------------------------------------------------ measuring

def measure_iqm(data):
    s = zcook_iqm.stats(zcook_iqm.read_iqm(data))
    return {'tris': s['triangles'], 'verts': s['vertices'], 'bones': s['bones'], 'weights': s['max_weights'],
            'frames': s['frames'], 'sequences': s['sequences']}


def measure_texture_bytes(kind, data):
    if kind == 'png':
        if data[:8] != zcook_tex.PNG_SIGNATURE or len(data) < 24 or data[12:16] != b'IHDR':
            raise zcook_tex.FormatError('not a PNG file')
        width, height = struct.unpack_from('>II', data, 16)
    else:
        if len(data) < 18:
            raise zcook_tex.FormatError('TGA is truncated (header)')
        width, height = struct.unpack_from('<HH', data, 12)
    if width < 1 or height < 1:
        raise zcook_tex.FormatError('image has no pixels')
    return {'width': width, 'height': height}


def measure_mdl(head):
    """Header of a Quake alias model (Quake/modelgen.h, mdl_t)."""
    if len(head) < 84 or head[:4] != b'IDPO':
        raise ValueError('not an alias model (no IDPO header)')
    version = struct.unpack_from('<i', head, 4)[0]
    if version != 6:
        raise ValueError('alias model version %d, expected 6' % version)
    skins, sw, sh, verts, tris, frames = struct.unpack_from('<6i', head, 48)
    return {'skins': skins, 'skin_width': sw, 'skin_height': sh, 'verts': verts, 'tris': tris, 'frames': frames}


def measure_spr(head):
    """Header of a Quake sprite (Quake/spritegn.h, dsprite_t)."""
    if len(head) < 36 or head[:4] != b'IDSP':
        raise ValueError('not a sprite (no IDSP header)')
    version, _type, _radius, width, height, frames = struct.unpack_from('<iifiii', head, 4)
    return {'version': version, 'width': width, 'height': height, 'frames': frames}


def measure_pcx(head):
    if len(head) < 128 or head[0] != 0x0A:
        raise ValueError('not a PCX file')
    xmin, ymin, xmax, ymax = struct.unpack_from('<4H', head, 4)
    return {'width': xmax - xmin + 1, 'height': ymax - ymin + 1}


def measure_wav(data):
    if len(data) < 12 or data[:4] != b'RIFF' or data[8:12] != b'WAVE':
        raise ValueError('not a RIFF WAVE file')
    pos, fmt, size = 12, None, None
    while pos + 8 <= len(data):
        cid, clen = struct.unpack_from('<4sI', data, pos)
        if cid == b'fmt ' and clen >= 16:
            fmt = struct.unpack_from('<HHIIHH', data, pos + 8)
        elif cid == b'data':
            size = min(clen, len(data) - pos - 8)
        pos += 8 + clen + (clen & 1)
    if fmt is None or size is None:
        raise ValueError('WAVE file without fmt or data chunk')
    _tag, channels, rate, _bps, align, bits = fmt
    seconds = size / float(align * rate) if align and rate else 0.0
    return {'rate': rate, 'channels': channels, 'bits': bits, 'seconds': round(seconds, 3)}


def measure_bytes(kind, data):
    if kind in ('png', 'tga'):
        return measure_texture_bytes(kind, data)
    return {'iqm': measure_iqm, 'mdl': measure_mdl, 'spr': measure_spr, 'pcx': measure_pcx,
            'wav': measure_wav}[kind](data)


def counts_text(kind, c):
    if not c:
        return '-'
    if kind == 'iqm':
        return '%d tris %d bones %dw %d fr' % (c['tris'], c['bones'], c['weights'], c['frames'])
    if kind == 'mdl':
        return '%d tris %d verts %d fr skin %dx%d' % (c['tris'], c['verts'], c['frames'], c['skin_width'],
                                                    c['skin_height'])
    if kind == 'spr':
        return '%dx%d %d fr' % (c['width'], c['height'], c['frames'])
    if kind == 'wav':
        return '%d Hz %d ch %d bit %.2fs' % (c['rate'], c['channels'], c['bits'], c['seconds'])
    return '%dx%d' % (c['width'], c['height'])


def limits_text(kind, rung):
    lim = kind_limits(kind, rung)
    parts = []
    if 'tris' in lim:
        parts.append('%d tris' % lim['tris'])
    if 'bones' in lim:
        parts += ['%d bones' % lim['bones'], '%dw' % lim['weights'], 'step %d' % lim['frame_step']]
    if 'max_side' in lim:
        parts.append('side %d' % lim['max_side'])
    return ' '.join(parts) or 'none'


# ------------------------------------------------------------------ file system

def sha256(data):
    return hashlib.sha256(data).hexdigest()


def native(base, rel):
    return os.path.join(base, *rel.split('/'))


def read_bytes(path):
    with open(path, 'rb') as f:
        return f.read()


def json_bytes(obj):
    return (json.dumps(obj, indent=1, sort_keys=True, ensure_ascii=True) + '\n').encode('ascii')


def is_reparse(path):
    """Symlink, or on Windows any reparse point (junction, mount point, ...)."""
    try:
        st = os.lstat(path)
    except OSError:
        return False
    if stat.S_ISLNK(st.st_mode):
        return True
    if getattr(st, 'st_file_attributes', 0) & getattr(stat, 'FILE_ATTRIBUTE_REPARSE_POINT', 0x400):
        # only links count: OneDrive placeholders and deduplicated files are reparse points too (review N2)
        tag = getattr(st, 'st_reparse_tag', None)
        if tag is None:
            return True
        return tag in (getattr(stat, 'IO_REPARSE_TAG_SYMLINK', 0xA000000C),
                       getattr(stat, 'IO_REPARSE_TAG_MOUNT_POINT', 0xA0000003))
    isjunction = getattr(os.path, 'isjunction', None)
    return bool(isjunction and isjunction(path))


def inside(path, root):
    path, root = os.path.normcase(path), os.path.normcase(root)
    return path == root or path.startswith(root.rstrip(os.sep) + os.sep)


class FileSystem:
    """Every access to a rung folder goes through FS_IMPL (the tests swap in an NTFS-like one)."""

    def resolve(self, path):
        return path

    def lexists(self, path):
        return os.path.lexists(self.resolve(path))

    def is_link(self, path):
        return is_reparse(self.resolve(path))

    def isdir(self, path):
        p = self.resolve(path)
        return os.path.isdir(p) and not is_reparse(p)

    def realpath(self, path):
        return os.path.realpath(self.resolve(path))

    def read(self, path):
        return read_bytes(self.resolve(path))

    def listdir(self, path):
        return sorted(os.listdir(self.resolve(path)))

    def mkdir(self, path):
        os.mkdir(self.resolve(path))

    def rmdir(self, path):
        os.rmdir(self.resolve(path))

    def remove(self, path):
        os.remove(self.resolve(path))

    def replace(self, src, dst):
        os.replace(self.resolve(src), self.resolve(dst))

    def create_excl(self, path, data):
        flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, 'O_BINARY', 0) | getattr(os, 'O_NOFOLLOW', 0)
        fd = os.open(self.resolve(path), flags, 0o644)
        try:
            view = memoryview(data)
            while view:
                view = view[os.write(fd, view):]
        finally:
            os.close(fd)


FS_IMPL = FileSystem()


def walk_rung(fs, root):
    """(files, links): relative names under root; links / junctions are listed, never followed."""
    files, links = [], []

    def walk(path, rel):
        for name in fs.listdir(path):
            p, r = os.path.join(path, name), (rel + '/' + name if rel else name)
            if fs.is_link(p):
                links.append(r)
            elif fs.isdir(p):
                walk(p, r)
            else:
                files.append(r)
    if fs.isdir(root):
        walk(root, '')
    return sorted(files), sorted(links)


class SafeRung:
    """Writes, replaces and removes inside DIR/rungR only, never through a link or junction."""

    def __init__(self, fs, game_dir, rung):
        self.fs, self.game_dir = fs, game_dir
        self.name = 'rung%d' % rung
        self.root = os.path.join(game_dir, self.name)

    def root_is_link(self):
        return self.fs.lexists(self.root) and self.fs.is_link(self.root)

    def check(self, rel):
        fs = self.fs
        if not rel or rel.startswith('/') or any(p in ('', '.', '..') for p in rel.split('/')):
            raise UnsafePath('unsafe path: %r' % rel)
        if self.root_is_link():
            raise UnsafePath('unsafe path: %s is a symlink/junction' % self.name)
        path, shown = self.root, self.name
        for part in rel.split('/'):
            path, shown = os.path.join(path, part), shown + '/' + part
            if fs.lexists(path) and fs.is_link(path):
                raise UnsafePath('unsafe path: %s is a symlink/junction' % shown)
        if fs.lexists(self.root):
            real_root = fs.realpath(self.root)
            parent = os.path.dirname(path)
            while not fs.lexists(parent) and len(parent) > len(self.root):
                parent = os.path.dirname(parent)
            if not inside(fs.realpath(parent), real_root):
                raise UnsafePath('unsafe path: %s/%s resolves outside %s' % (self.name, rel, self.name))
        return path

    def ensure_dirs(self, rel):
        fs = self.fs
        if not fs.lexists(self.root):
            if not inside(fs.realpath(os.path.dirname(self.root)), os.path.realpath(self.game_dir)):
                raise UnsafePath('unsafe path: the game folder moved')
            fs.mkdir(self.root)
        if fs.is_link(self.root) or not fs.isdir(self.root):
            raise UnsafePath('unsafe path: %s is not a plain folder' % self.name)
        parts = rel.split('/')[:-1]
        for i in range(len(parts)):
            sub = '/'.join(parts[:i + 1])
            path = self.check(sub)
            if not fs.lexists(path):
                fs.mkdir(path)
            if fs.is_link(path) or not fs.isdir(path):
                raise UnsafePath('unsafe path: %s/%s is not a plain folder' % (self.name, sub))

    def read(self, rel):
        return self.fs.read(self.check(rel))

    def write(self, rel, data):
        fs = self.fs
        self.ensure_dirs(rel)
        path = self.check(rel)
        tmp = path + TMP_SUFFIX
        if fs.lexists(tmp):
            self.remove_tmp(rel + TMP_SUFFIX)
        fs.create_excl(tmp, data)           # O_EXCL: never opens an existing file or link
        try:
            self.check(rel)
            fs.replace(tmp, path)
        except Exception:
            try:
                fs.remove(tmp)
            except OSError:
                pass
            raise

    def remove_tmp(self, rel):
        """Remove a leftover *.zcook-tmp (reserved suffix); a link is removed itself, never followed."""
        parent = rel.rsplit('/', 1)[0] if '/' in rel else None
        base = self.check(parent) if parent else self.root
        if parent is None and self.root_is_link():
            raise UnsafePath('unsafe path: %s is a symlink/junction' % self.name)
        self.fs.remove(os.path.join(base, rel.rsplit('/', 1)[-1]))

    def remove(self, rel):
        self.fs.remove(self.check(rel))
        parts = rel.split('/')[:-1]
        while parts:
            try:
                path = self.check('/'.join(parts))
                if self.fs.listdir(path):
                    return
                self.fs.rmdir(path)
            except OSError:
                return
            parts.pop()


# ------------------------------------------------------------------ manifest

def new_manifest():
    return {'tool': 'zcook', 'version': 2, 'files': {}, 'reports': {}}


def _safe_rel(rel):
    return (isinstance(rel, str) and rel and not rel.startswith('/') and '\\' not in rel and ':' not in rel
            and not any(p in ('', '.', '..') for p in rel.split('/')))


def _int(v):
    return type(v) is int and v >= 0


def _hex(v):
    return isinstance(v, str) and HEX64.match(v) is not None


def manifest_errors(man):
    if not isinstance(man, dict) or man.get('tool') != 'zcook':
        return ['not a zcook manifest']
    errs = []
    if type(man.get('version')) is not int:
        errs.append('version missing or not an integer')
    files, reports = man.get('files'), man.get('reports')
    if not isinstance(files, dict):
        return errs + ['files missing or not an object']
    if not isinstance(reports, dict):
        errs.append('reports missing or not an object')
    else:
        for k, v in reports.items():
            if k not in (REPORT_TXT, REPORT_JSON) or not _hex(v):
                errs.append('reports: bad entry %r' % k)
    pend = man.get('reports_pending', {})
    if not isinstance(pend, dict) or any(k.split(':')[0] not in (REPORT_TXT, REPORT_JSON) or not _hex(v)
                                         for k, v in pend.items()):
        errs.append('reports_pending: wrong type or entry')
    seen = {}
    for rel, e in files.items():
        if not _safe_rel(rel):
            errs.append('unsafe path %r' % rel)
            continue
        if rel.casefold() in seen:
            errs.append('%r and %r differ only in case' % (seen[rel.casefold()], rel))
        seen[rel.casefold()] = rel
        if not isinstance(e, dict):
            errs.append('%s: entry is not an object' % rel)
            continue
        bad = [k for k, ok in (('source', _safe_rel(e.get('source'))), ('source_size', _int(e.get('source_size'))),
                               ('source_sha256', _hex(e.get('source_sha256'))), ('sha256', _hex(e.get('sha256'))),
                               ('size', _int(e.get('size'))), ('cooker', e.get('cooker') in COOKERS.values()),
                               ('options', isinstance(e.get('options'), dict)),
                               ('notes', isinstance(e.get('notes'), list)
                                and all(isinstance(n, str) for n in e.get('notes'))),
                               ('pending', type(e.get('pending', False)) is bool),
                               ('prev_sha256', e.get('prev_sha256') is None or _hex(e.get('prev_sha256'))))
               if not ok]
        inputs = e.get('inputs')
        if not (isinstance(inputs, list) and inputs and all(
                isinstance(i, dict) and _safe_rel(i.get('path')) and _int(i.get('size')) and _hex(i.get('sha256'))
                for i in inputs)):
            bad.append('inputs')
        if bad:
            errs.append('%s: missing or wrong %s' % (rel, ', '.join(bad)))
    return errs


def load_manifest(fs, rung_dir):
    path = os.path.join(rung_dir, MANIFEST)
    if not fs.lexists(path):
        return new_manifest()
    if fs.is_link(path):
        raise UsageError('manifest %s is a symlink/junction: untrusted, nothing was removed or written' % path)
    try:
        man = json.loads(fs.read(path).decode('utf-8'))
    except (ValueError, OSError) as exc:
        raise UsageError('manifest %s is unreadable (%s): untrusted, nothing was removed or written; '
                         'fix or remove it by hand' % (path, exc)) from None
    errs = manifest_errors(man)
    if errs:
        raise UsageError('manifest %s is untrusted, nothing was removed or written; fix or remove it by hand: %s'
                         % (path, '; '.join(errs[:5]) + (' ...' if len(errs) > 5 else '')))
    return man


# ------------------------------------------------------------------ sources

class Asset:
    __slots__ = ('rel', 'kind', 'cooker', 'path', 'zsk_rel', 'inputs', 'data', 'zsk_text', 'unsafe')

    def __init__(self, game_dir, rel):
        self.rel = rel
        ext = os.path.splitext(rel)[1].lower()
        self.kind = ext[1:]
        self.cooker = COOKERS.get(ext)
        self.path = native(game_dir, rel)
        self.zsk_rel = None
        self.inputs = self.data = self.zsk_text = self.unsafe = None
        if self.kind == 'iqm':
            zsk = os.path.splitext(rel)[0] + '.zsk'        # the engine's own rule (r_skel.c)
            if os.path.isfile(native(game_dir, zsk)):
                self.zsk_rel = zsk
        for r in [rel] + ([self.zsk_rel] if self.zsk_rel else []):
            self.unsafe = self.unsafe or source_problem(game_dir, r)

    def outputs(self):
        if self.kind == 'iqm':
            return [self.rel] + ([os.path.splitext(self.rel)[0] + '.zsk'] if self.zsk_rel else [])
        return [self.rel]

    def load(self, game_dir):
        """Read the sources once; inputs = [{path, size, sha256}] in a fixed order."""
        if self.inputs is not None:
            return
        if self.unsafe:
            raise OSError(self.unsafe)
        self.data = read_bytes(self.path)
        inputs = [{'path': self.rel, 'size': len(self.data), 'sha256': sha256(self.data)}]
        if self.zsk_rel:
            raw = read_bytes(native(game_dir, self.zsk_rel))
            inputs.append({'path': self.zsk_rel, 'size': len(raw), 'sha256': sha256(raw)})
            self.zsk_text = raw.decode('utf-8')
        self.inputs = inputs


def source_problem(game_dir, rel):
    real_game = os.path.realpath(game_dir)
    real = os.path.realpath(native(game_dir, rel))
    if not inside(real, real_game):
        return 'unsafe source: %s resolves outside the game folder' % rel
    parts = os.path.relpath(real, real_game).split(os.sep)
    if any(RUNG_DIR_RE.match(p) for p in parts[:-1]):
        return 'unsafe source: %s resolves into a rung folder (%s)' % (rel, '/'.join(parts))
    return None


def scan(game_dir, log):
    """(assets, skipped folders).  rungN, backup and linked folders are never sources."""
    assets, skipped = [], []
    for top in SCAN_DIRS:
        base = os.path.join(game_dir, top)
        if not os.path.isdir(base):
            continue
        for folder, subdirs, names in os.walk(base):
            keep = []
            for d in sorted(subdirs):
                rel = os.path.relpath(os.path.join(folder, d), game_dir).replace(os.sep, '/')
                if d.lower().startswith(BACKUP_PREFIXES):
                    skipped.append((rel, 'backup folder'))
                elif RUNG_DIR_RE.match(d):
                    skipped.append((rel, 'rung folder, never a source'))
                elif is_reparse(os.path.join(folder, d)):
                    skipped.append((rel, 'link or junction, not followed'))
                else:
                    keep.append(d)
            subdirs[:] = keep
            for name in sorted(names):
                ext = os.path.splitext(name)[1].lower()
                if ext in COOKERS or ext in MEASURED:
                    rel = os.path.relpath(os.path.join(folder, name), game_dir).replace(os.sep, '/')
                    assets.append(Asset(game_dir, rel))
    skipped.sort()
    for rel, why in skipped:
        log('skipped %s/ (%s)' % (rel, why))
    assets.sort(key=lambda a: a.rel)
    return assets, skipped


# ------------------------------------------------------------------ what a rung folder holds

def info(rel, fresh=False, options=None, counts=None, link=False):
    return {'rel': rel, 'fresh': fresh, 'options': options, 'counts': counts, 'link': link}


class RungView:
    """Files of rung r as the engine would find them: exact name first, then any case variant
    (NTFS), and anything below a link/junction.  fresh = an up-to-date zcook output."""

    def __init__(self, game_dir, rung, assets_by_rel, entries=None, links=()):
        self.game_dir, self.rung, self.assets = game_dir, rung, assets_by_rel
        self.safe = SafeRung(FS_IMPL, game_dir, rung)
        self.entries, self.links = entries, set(links)
        self.root_link = False
        if entries is not None:
            self._index()

    def _index(self):
        self.cf = {}
        for rel in sorted(self.entries):
            self.cf.setdefault(rel.casefold(), rel)
        self.links_cf = {l.casefold() for l in self.links}

    def _load(self):
        if self.entries is not None:
            return
        fs, self.entries = FS_IMPL, {}
        if self.safe.root_is_link():
            self.root_link = True
            self._index()
            return
        try:
            man = load_manifest(fs, self.safe.root)
        except UsageError:
            man = new_manifest()                # untrusted: nothing in it counts as fresh
        files, links = walk_rung(fs, self.safe.root)
        self.links = set(links)
        for rel in files:
            if rel.endswith(TMP_SUFFIX) or rel.casefold() in TOOL_FILES_CF:
                continue
            e = man['files'].get(rel)
            item = info(rel)
            asset = self.assets.get(e['source']) if e and not e.get('pending') else None
            if asset is not None and asset.cooker:
                try:
                    asset.load(self.game_dir)
                    if (e['inputs'] == asset.inputs and e['cooker'] == asset.cooker
                            and sha256(self.safe.read(rel)) == e['sha256']):
                        item['fresh'], item['options'] = True, e['options']
                except COOK_ERRORS:
                    pass
            self.entries[rel] = item
        self._index()

    def lookup(self, rel):
        self._load()
        if self.root_link:
            path = native(self.safe.root, rel)
            return info(rel, link=True) if os.path.isfile(path) else None
        if rel in self.entries:
            return self.entries[rel]
        hit = self.cf.get(rel.casefold())
        if hit is not None:
            return self.entries[hit]
        parts = rel.split('/')
        for i in range(1, len(parts) + 1):
            if '/'.join(parts[:i]).casefold() in self.links_cf:
                return info(rel, link=True) if os.path.isfile(native(self.safe.root, rel)) else None
        return None

    def counts(self, item, kind):
        if item['counts'] is None and not item['link']:
            try:
                item['counts'] = measure_bytes(kind, self.safe.read(item['rel']))
            except COOK_ERRORS:
                return None
        return item['counts']


def first_in_chain(views, low, rel):
    for r in range(low, TOP_RUNG + 1):
        item = views[r].lookup(rel)
        if item is not None:
            return r, item
    return None


def served_from_above(views, asset, rung):
    """(r, item) when the engine's next file in the chain is a fresh zcook output made with
    exactly rung R's cooker options that fits rung R; else None."""
    hits = [first_in_chain(views, rung + 1, o) for o in asset.outputs()]
    if not hits[0] or any(h is None or h[0] != hits[0][0] for h in hits):
        return None
    options = cook_options(asset.cooker, rung)
    if any(not h[1]['fresh'] or h[1]['options'] != options for h in hits):
        return None
    r, item = hits[0]
    counts = views[r].counts(item, asset.kind)
    if counts is None or violations(asset.kind, counts, rung):
        return None
    return r, item


def check_served(row, asset, views, rung):
    """Set row['served'] / ['served_counts'] / ['over'] from the file the engine would load."""
    outs = asset.outputs() if asset.cooker else [asset.rel]
    hits = [first_in_chain(views, rung, o) for o in outs]
    over = []
    if hits[0] is None:
        row['served'], counts, item = 'plain', row['source'], None
    else:
        r, item = hits[0]
        row['served'] = 'rung%d/%s' % (r, item['rel'])
        counts = views[r].counts(item, asset.kind)
        if counts is None:
            over.append('served file %s could not be checked (%s)' % (
                row['served'], 'link or junction' if item['link'] else 'unreadable'))
    row['served_counts'] = counts
    if counts is not None:
        over += violations(asset.kind, counts, rung)
    step = limits(rung)['frame_step']
    if asset.kind == 'iqm' and step > 1 and animated(row['source']):
        if not (item and item['fresh'] and item['options'] == cook_options('zcook_iqm', rung)):
            over.append('frame step %d not applied (%s)' % (step, row['served']))
    if asset.kind == 'iqm' and asset.zsk_rel:
        rz = 'rung%d' % hits[1][0] if hits[1] else 'plain'
        ri = 'rung%d' % hits[0][0] if hits[0] else 'plain'
        if rz != ri:
            over.append('.iqm from %s but .zsk from %s' % (ri, rz))
    row['over'] = over


# ------------------------------------------------------------------ one rung

def run_cooker(asset, rung):
    notes = []

    def log(msg):
        if msg.startswith(('WARNING', 'note:')):
            notes.append(msg)
    opts = cook_options(asset.cooker, rung)
    if asset.cooker == 'zcook_iqm':
        out, zsk_out, _info = zcook_iqm.cook(asset.data, asset.zsk_text, max_weights=opts['weights'],
                                             max_bones=opts['bones'], max_tris=opts['tris'],
                                             frame_step=opts['frame_step'], drop_zsk=opts['drop_zsk'], log=log)
        blobs = {asset.rel: out}
        if asset.zsk_rel:
            blobs[asset.outputs()[1]] = zsk_out.encode('utf-8')
        return blobs, measure_iqm(out), notes
    image = (zcook_tex.decode_png(asset.data) if asset.kind == 'png' else zcook_tex.decode_tga(asset.data))
    image = zcook_tex.cook(image, opts['max_side'], opts['colors'], opts['dither'], opts['pow2'])
    data = zcook_tex.encode_image(image, asset.rel, opts['rle'])
    return {asset.rel: data}, {'width': image.width, 'height': image.height}, notes


class RungCook:
    """State of one rung while it is cooked; the manifest on disk is kept crash-consistent:
    an output is announced as pending (with its new and previous hash) before it is replaced
    and finalised after, so a killed run never leaves an unowned file."""

    def __init__(self, game_dir, rung, assets, views, args, log):
        self.game_dir, self.rung, self.assets, self.views, self.args, self.log = (
            game_dir, rung, assets, views, args, log)
        self.fs = FS_IMPL
        self.safe = SafeRung(self.fs, game_dir, rung)
        self.name = 'rung%d' % rung
        self.dry = args.dry_run
        self.problems = []
        self.run = {'written': [], 'kept': 0, 'removed': []}
        if self.safe.root_is_link():
            self.problems.append('%s is a symlink/junction: nothing in it is read, written or removed' % self.name)
            self.manifest, files, links = new_manifest(), [], []
            self.blocked = True
        else:
            self.manifest = load_manifest(self.fs, self.safe.root)
            files, links = walk_rung(self.fs, self.safe.root)
            self.blocked = False
        self.old = self.manifest['files']
        self.owned_cf = {k.casefold(): k for k in self.old}
        self.tmps = [f for f in files + links if f.endswith(TMP_SUFFIX)]
        self.disk = set(f for f in files if not f.endswith(TMP_SUFFIX) and f.casefold() not in TOOL_FILES_CF)
        self.links = set(f for f in links if not f.endswith(TMP_SUFFIX))
        self.work = dict(self.old)              # the manifest as it stands on disk
        self.keep = {}                          # casefold -> (rel, entry) of the new manifest
        self.fresh = {}                         # rel -> (options, counts) of up-to-date outputs

    # -- disk helpers
    def disk_names(self, rel):
        cf = rel.casefold()
        return sorted(n for n in self.disk | self.links if n.casefold() == cf)

    def disk_sha(self, rel):
        try:
            return sha256(self.safe.read(rel))
        except OSError:
            return None

    def is_ours(self, rel, entry):
        """The file on disk is the one the manifest says we wrote. A pending entry (interrupted run)
        accepts its new or its previous content and nothing else, so a hand edit is never taken (review N1)."""
        sha = self.disk_sha(rel)
        if entry.get('pending'):
            return sha is not None and sha in (entry['sha256'], entry.get('prev_sha256'))
        return sha == entry['sha256']

    def save(self):
        if self.dry:
            return
        self.manifest['files'] = dict(sorted(self.work.items()))
        self.safe.write(MANIFEST, json_bytes(self.manifest))

    def keep_old(self, keys):
        for k in keys:
            if k:
                self.keep[k.casefold()] = (k, self.old[k])

    # -- the asset loop
    def cook_asset(self, asset, row, seen):
        args, rung = self.args, self.rung
        if asset.unsafe:
            row['result'] = 'FAILED' if asset.cooker else 'not cookable'
            row['reason'] = asset.unsafe
            return
        cf = asset.rel.casefold()
        if cf in seen:
            row['result'] = 'FAILED' if asset.cooker else 'not cookable'
            row['reason'] = 'name differs only in case from %s (one file on Windows)' % seen[cf]
            return
        seen[cf] = asset.rel
        try:
            if not asset.cooker:
                with open(asset.path, 'rb') as f:
                    data = f.read() if asset.kind == 'wav' else f.read(128)
                row['source'] = dict(measure_bytes(asset.kind, data), bytes=os.path.getsize(asset.path))
            else:
                asset.load(self.game_dir)
                row['source'] = dict(measure_bytes(asset.kind, asset.data), bytes=len(asset.data))
        except COOK_ERRORS as exc:
            row['result'] = 'FAILED' if asset.cooker else 'not cookable'
            row['reason'] = ('cannot read the source: %s' if asset.cooker else 'unreadable: %s') % exc
            return
        if not asset.cooker:
            row['result'], row['reason'] = 'not cookable', 'no cooker yet'
            return

        outs = asset.outputs()
        keys = {o: self.owned_cf.get(o.casefold()) for o in outs}
        foreign = [n for o in outs for n in self.disk_names(o) if n != keys[o] or n in self.links]
        if foreign:
            row['result'] = 'foreign file, left alone'
            row['reason'] = ', '.join('%s/%s' % (self.name, n) for n in foreign)
            self.keep_old(k for k in keys.values() if k not in foreign)
            self.log('foreign %s: %s left alone' % (asset.rel, row['reason']))
            return
        modified = [k for k in keys.values() if k and k in self.disk and not self.is_ours(k, self.old[k])]
        if modified and not args.force:
            row['result'] = 'FAILED'
            row['reason'] = 'cooked output %s was modified by hand; left alone (use --force to overwrite)' % (
                ', '.join('%s/%s' % (self.name, k) for k in modified))
            self.keep_old(keys.values())
            self.log('FAILED %s: %s' % (asset.rel, row['reason']))
            return
        if not source_violations(asset.kind, row['source'], rung):
            row['result'] = 'ok'
            return                              # any old output of ours is removed later
        if served_from_above(self.views, asset, rung):
            row['result'] = 'ok'
            row['reason'] = 'a fresh higher-rung file made with the same cooker options is served'
            return

        options = cook_options(asset.cooker, rung)
        fresh = all(keys[o] == o and o in self.disk and not self.old[o].get('pending')
                    and self.old[o]['inputs'] == asset.inputs and self.old[o]['cooker'] == asset.cooker
                    and self.old[o]['options'] == options and o not in modified for o in outs)
        if fresh:
            try:
                row['cooked'] = dict(measure_bytes(asset.kind, self.safe.read(asset.rel)),
                                     bytes=self.old[asset.rel]['size'])
            except COOK_ERRORS:
                fresh = False
        if fresh:
            row['result'], row['notes'] = 'cooked', list(self.old[asset.rel]['notes'])
            self.run['kept'] += 1
            for o in outs:
                self.keep[o.casefold()] = (o, self.old[o])
                self.fresh[o] = (options, row['cooked'])
            return
        try:
            blobs, counts, notes = run_cooker(asset, rung)
        except COOK_ERRORS as exc:
            row['result'], row['reason'] = 'FAILED', '%s: %s' % (type(exc).__name__, exc)
            self.log('FAILED %s: %s' % (asset.rel, row['reason']))
            return
        counts['bytes'] = len(blobs[asset.rel])
        entries = {o: {'source': asset.rel, 'source_size': asset.inputs[0]['size'],
                       'source_sha256': asset.inputs[0]['sha256'], 'inputs': asset.inputs, 'cooker': asset.cooker,
                       'options': options, 'sha256': sha256(blobs[o]), 'size': len(blobs[o]), 'notes': notes}
                   for o in outs}
        error = self.write_group(outs, keys, blobs, entries)
        if error:
            row['result'], row['reason'] = 'FAILED', error
            self.log('FAILED %s: %s' % (asset.rel, error))
            return
        row['result'], row['cooked'], row['notes'] = 'cooked', counts, notes
        for o in outs:
            self.keep[o.casefold()] = (o, entries[o])
            self.fresh[o] = (options, counts)
        self.log('%s %s: %s -> %s' % ('would cook' if self.dry else 'cooked', asset.rel,
                                      counts_text(asset.kind, row['source']), counts_text(asset.kind, counts)))

    def write_group(self, outs, keys, blobs, entries):
        """Write the outputs of one asset (an .iqm and its .zsk together).  On any error the
        files of the group that are ours are removed again, so the engine serves the plain pair."""
        if self.dry:
            self.run['written'] += [o for o in outs if not (o in self.disk and self.disk_sha(o) == entries[o]['sha256'])]
            return None
        prev = {o: self.old[keys[o]]['sha256'] if keys[o] else None for o in outs}
        try:
            for o in outs:                      # case-only rename: drop our old spelling first
                k = keys[o]
                if k and k != o:
                    if k in self.disk:
                        self.safe.remove(k)
                        self.disk.discard(k)
                    self.work.pop(k, None)
                    self.save()
                    prev[o] = None
            for o in outs:
                self.work[o] = dict(entries[o], pending=True, prev_sha256=prev[o])
            self.save()
            for o in outs:
                if o in self.disk and self.disk_sha(o) == entries[o]['sha256']:
                    continue
                self.safe.write(o, blobs[o])
                self.disk.add(o)
                self.run['written'].append(o)
            for o in outs:
                self.work[o] = entries[o]
            self.save()
            return None
        except OSError as exc:
            msg = 'write failed: %s' % exc
            left = []
            for o in outs:
                if o not in self.disk:
                    self.work.pop(o, None)
                    continue
                if self.disk_sha(o) in (entries[o]['sha256'], prev[o]):
                    try:
                        self.safe.remove(o)
                        self.disk.discard(o)
                        self.work.pop(o, None)
                        continue
                    except OSError:
                        pass
                left.append(o)
            try:
                if not self.blocked:
                    self.save()
            except OSError as exc2:
                self.problems.append('%s/%s: manifest not saved (%s)' % (self.name, MANIFEST, exc2))
            for o in left:                      # still on disk, still claimed (pending): next run redoes it
                self.keep[o.casefold()] = (o, self.work.get(o, dict(entries[o], pending=True, prev_sha256=prev[o])))
                self.problems.append('%s/%s: could not be rolled back after a failed write' % (self.name, o))
            return msg + ('; the group was rolled back, the plain files are served' if not left else '')

    def remove_stale(self, rows):
        by_source = {r['path']: r for r in rows}
        failed_sources = set()
        for k in sorted(self.work, key=lambda k: (self.work[k]['source'], k)):
            kept = self.keep.get(k.casefold())
            if kept and kept[0] == k:
                continue
            entry = self.work[k]
            if k not in self.disk:
                self.work.pop(k)
                continue
            ours = self.is_ours(k, entry)
            if not ours and not self.args.force:
                self.keep[k.casefold()] = (k, entry)
                self.problems.append('%s/%s: stale cooked file (source %s) was modified by hand; left alone '
                                     '(use --force to remove)' % (self.name, k, entry['source']))
                continue
            if entry['source'] in failed_sources:
                self.keep[k.casefold()] = (k, entry)
                continue
            if not self.dry:
                try:
                    self.safe.remove(k)
                    self.work.pop(k)
                    self.save()
                except OSError as exc:
                    self.problems.append('%s/%s: could not remove (%s)' % (self.name, k, exc))
                    self.keep[k.casefold()] = (k, entry)
                    failed_sources.add(entry['source'])
                    continue
            self.disk.discard(k)
            self.run['removed'].append(k)
            src = by_source.get(entry['source'])
            self.log('%s %s/%s (%s)' % ('would remove' if self.dry else 'removed', self.name, k,
                                        'source gone' if src is None else src['result']))

    def planned_view(self, by_rel):
        entries = {}
        for _cf, (rel, _entry) in self.keep.items():
            if rel in self.disk or rel in self.fresh:
                options, counts = self.fresh.get(rel, (None, None))
                keep_counts = dict(counts) if counts and not rel.endswith('.zsk') else None
                entries[rel] = info(rel, fresh=rel in self.fresh, options=options, counts=keep_counts)
        for rel in self.disk:
            entries.setdefault(rel, info(rel))
        return RungView(self.game_dir, self.rung, by_rel, entries, self.links)

    def foreign_files(self):
        out = []
        for n in sorted(self.disk | self.links):
            kept = self.keep.get(n.casefold())
            if not kept or kept[0] != n or n in self.links:
                out.append(n)
        return out


def cook_rung(game_dir, rung, assets, views, args, log):
    """Cook one rung.  Returns (report dict, planned view of this rung, exit code)."""
    log('== rung %d (%s)' % (rung, RUNG_LABEL.get(rung, '')))
    rc = RungCook(game_dir, rung, assets, views, args, log)
    if not rc.dry and not rc.blocked:
        for t in rc.tmps:
            try:
                rc.safe.remove_tmp(t)
            except OSError as exc:
                rc.problems.append('%s/%s: leftover temp file not removed (%s)' % (rc.name, t, exc))
    rows, seen = [], {}
    for asset in assets:
        row = {'path': asset.rel, 'kind': asset.kind, 'limits': kind_limits(asset.kind, rung), 'source': None,
               'result': None, 'reason': None, 'cooked': None, 'served': None, 'served_counts': None, 'over': [],
               'notes': []}
        rows.append(row)
        rc.cook_asset(asset, row, seen)
    rc.remove_stale(rows)
    by_rel = {a.rel: a for a in assets}
    views[rung] = rc.planned_view(by_rel)
    for asset, row in zip(assets, rows):
        if row['source'] is not None and not asset.unsafe:
            check_served(row, asset, views, rung)
    foreign = rc.foreign_files()
    report = build_report(rung, rows, foreign, rc.problems, args)
    code = 1 if (report['totals']['blocking'] or rc.problems) else 0
    log('rung %d, this run: %d file(s) %s, %d cooked asset(s) up to date, %d file(s) %s'
        % (rung, len(rc.run['written']), 'would be written' if rc.dry else 'written', rc.run['kept'],
           len(rc.run['removed']), 'would be removed' if rc.dry else 'removed'))
    if not rc.dry and not rc.blocked:
        try:
            code = max(code, write_reports(rc, report, log))
        except OSError as exc:
            log('WARNING: %s: report/manifest not written (%s)' % (rc.name, exc))
            code = 1
    return report, code


def write_reports(rc, report, log):
    """Reports are announced in reports_pending before they are replaced (crash-consistent)."""
    code = 0
    rc.work = {rel: entry for rel, entry in sorted(rc.keep.values())}
    rc.manifest['version'] = new_manifest()['version']
    known = rc.manifest['reports']
    pending = rc.manifest.pop('reports_pending', {})
    if 'generated' in report and known.get(REPORT_JSON) and known.get(REPORT_TXT):
        try:                                # only the time would change: keep the reports as they are
            old = json.loads(rc.safe.read(REPORT_JSON).decode('utf-8'))
            if (rc.disk_sha(REPORT_JSON) == known[REPORT_JSON] and rc.disk_sha(REPORT_TXT) == known[REPORT_TXT]
                    and 'generated' in old and dict(old, generated=None) == json.loads(
                        json_bytes(dict(report, generated=None)).decode('ascii'))):
                report = old
        except (OSError, ValueError):
            pass
    todo, final = {}, {}
    for name, blob in ((REPORT_TXT, report_text(report).encode('utf-8')), (REPORT_JSON, json_bytes(report))):
        present = rc.fs.lexists(os.path.join(rc.safe.root, name))
        current = (rc.disk_sha(name) or 'unreadable') if present else None
        ours = current in (known.get(name), pending.get(name), pending.get(name + ':prev'))
        if present and not ours and not rc.args.force:
            log('WARNING: %s/%s was not written by zcook (or was edited); left alone (use --force)' % (rc.name, name))
            code = 1
            continue
        final[name] = sha256(blob)
        if current != final[name]:
            todo[name] = blob
    rc.manifest['files'] = dict(sorted(rc.work.items()))
    if todo:
        rc.manifest['reports'] = {n: v for n, v in known.items() if n not in final}
        rc.manifest['reports'].update({n: v for n, v in known.items() if n in final and n not in todo})
        rc.manifest['reports_pending'] = {n: sha256(b) for n, b in todo.items()}
        for n in todo:
            if n in known:
                rc.manifest['reports_pending'][n + ':prev'] = known[n]
        rc.safe.write(MANIFEST, json_bytes(rc.manifest))
        for n, b in sorted(todo.items()):
            rc.safe.write(n, b)
        del rc.manifest['reports_pending']
    rc.manifest['reports'] = final
    blob = json_bytes(rc.manifest)
    if rc.disk_sha(MANIFEST) != sha256(blob):
        rc.safe.write(MANIFEST, blob)
    return code


# ------------------------------------------------------------------ report

def build_report(rung, rows, foreign_files, problems, args):
    totals = {'assets': len(rows), 'cooked': 0, 'ok': 0, 'not_cookable': 0, 'failed': 0, 'foreign': 0,
              'over_budget': 0, 'blocking': 0, 'source_tris': 0, 'served_tris': 0, 'source_texels': 0,
              'served_texels': 0, 'cooked_bytes': 0}
    over = []
    for row in rows:
        res = row['result']
        totals[{'cooked': 'cooked', 'ok': 'ok', 'not cookable': 'not_cookable', 'FAILED': 'failed',
                'foreign file, left alone': 'foreign'}[res]] += 1
        src, served = row['source'] or {}, row['served_counts'] or {}
        if row['kind'] in ('iqm', 'mdl'):
            totals['source_tris'] += src.get('tris', 0)
            totals['served_tris'] += served.get('tris', 0)
        elif row['kind'] in ('png', 'tga', 'pcx'):
            totals['source_texels'] += src.get('width', 0) * src.get('height', 0)
            totals['served_texels'] += served.get('width', 0) * served.get('height', 0)
        if res == 'cooked':
            totals['cooked_bytes'] += row['cooked'].get('bytes', 0)
        cookable = row['kind'] in ('iqm', 'png', 'tga')
        blocking = res == 'FAILED' or (row['over'] and (cookable or row['served'] not in (None, 'plain')))
        if row['over']:
            totals['over_budget'] += 1
        if blocking:
            totals['blocking'] += 1
        if row['over'] or res == 'FAILED':
            over.append({'path': row['path'], 'kind': row['kind'], 'result': res, 'over': row['over'],
                         'served': row['served'], 'reason': row['reason']})
    report = {'tool': 'zcook', 'rung': rung, 'label': RUNG_LABEL.get(rung, ''), 'limits': limits(rung),
              'assets': rows, 'totals': totals, 'over_budget': over,
              'foreign_files': ['rung%d/%s' % (rung, o) for o in foreign_files],
              'skipped_folders': args.skipped, 'problems': problems}
    if not args.no_timestamp:
        report['generated'] = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())
    return report


ROW = '%-26s %-4s %-10s %-44s %-32s %-48s %s'


def report_text(rep, dry=False):
    lim = rep['limits']
    lines = ['zcook report: rung %d (%s)%s' % (rep['rung'], rep['label'], '  [DRY RUN, nothing written]'
                                                if dry else '')]
    if 'generated' in rep:
        lines.append('generated %s' % rep['generated'])
    lines.append('limits: model %d tris, %d bones, %d weight(s)/vertex, frame step %d%s; texture longest side %d '
                 '(%s colours when cooked). Checked on the file the engine serves (rung%d .. rung3, plain).'
                 % (lim['tris'], lim['bones'], lim['weights'], lim['frame_step'],
                    ' (an animated model fits only when cooked with it)' if lim['frame_step'] > 1 else '',
                    lim['max_side'], lim['colors'] or 'all', rep['rung']))
    lines.append('')
    lines.append(ROW % ('asset', 'kind', 'result', 'source', 'limit', 'served', 'note'))
    for row in rep['assets']:
        src = counts_text(row['kind'], row['source'])
        if row['source'] and 'bytes' in row['source']:
            src += ' %dB' % row['source']['bytes']
        served = '-'
        if row['served']:
            served = '%s %s' % ('plain' if row['served'] == 'plain' else row['served'].split('/')[0],
                                counts_text(row['kind'], row['served_counts']))
        note = []
        if row['reason']:
            note.append(row['reason'])
        if row['over']:
            note.append('OVER: ' + ', '.join(row['over']))
        note += row['notes']
        result = 'not cooked' if row['result'] == 'not cookable' else row['result']
        if result.startswith('foreign'):
            result = 'foreign'
        lines.append(ROW % (row['path'], row['kind'], result, src, limits_text(row['kind'], rep['rung']), served,
                            '; '.join(note)))
    t = rep['totals']
    lines += ['', 'totals: %d assets: %d cooked, %d ok, %d not cookable, %d failed, %d foreign; cooked bytes %d'
              % (t['assets'], t['cooked'], t['ok'], t['not_cookable'], t['failed'], t['foreign'], t['cooked_bytes']),
              'triangles (models) %d -> %d served; texels %d -> %d served'
              % (t['source_tris'], t['served_tris'], t['source_texels'], t['served_texels'])]
    lines.append('')
    if rep['over_budget']:
        lines.append('still over budget / failed on rung %d:' % rep['rung'])
        for o in rep['over_budget']:
            tag = ' (not cookable: no cooker yet)' if o['result'] == 'not cookable' else ''
            why = ' - %s' % o['reason'] if o['result'] == 'FAILED' and o['reason'] else ''
            where = ' [served: %s]' % o['served'] if o['served'] else ''
            lines.append('  %s [%s]: %s%s%s%s' % (o['path'], o['result'], ', '.join(o['over']) or 'budget not checked',
                                                  where, tag, why))
    else:
        lines.append('everything fits rung %d' % rep['rung'])
    for item in rep['foreign_files']:
        lines.append('foreign file, left alone: %s' % item)
    for item in rep['problems']:
        lines.append('problem: %s' % item)
    for rel, why in rep['skipped_folders']:
        lines.append('skipped folder: %s/ (%s)' % (rel, why))
    return '\n'.join(line.rstrip() for line in lines) + '\n'


# ------------------------------------------------------------------ CLI

def main(argv=None, out=None):
    out = out or sys.stdout
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(errors='backslashreplace')
        except (AttributeError, ValueError):
            pass
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--game-dir', metavar='DIR', required=True, help='game directory (holds models/, textures/ ...)')
    group = ap.add_mutually_exclusive_group(required=True)
    group.add_argument('--rung', type=int, choices=RUNGS, help='power-scale rung to cook for')
    group.add_argument('--all', action='store_true', help='cook rungs %d..0 (top first, for the fallback chain)'
                       % TOP_RUNG)
    ap.add_argument('--dry-run', action='store_true', help='print what would happen, write nothing')
    ap.add_argument('--force', action='store_true', help='overwrite / remove cooked files that were edited by hand '
                    '(files zcook did not write are never touched)')
    ap.add_argument('--no-timestamp', action='store_true', help='leave the generated field out of the report')
    args = ap.parse_args(argv)

    def log(msg):
        print(msg, file=out)
    game_dir = os.path.abspath(args.game_dir)
    if not os.path.isdir(game_dir):
        print('zcook: error: %s is not a directory' % args.game_dir, file=sys.stderr)
        return 2
    rungs = sorted(RUNGS, reverse=True) if args.all else [args.rung]
    try:
        # every manifest of a rung we will touch is checked first: an untrusted one stops the run
        for r in rungs:
            safe = SafeRung(FS_IMPL, game_dir, r)
            if not safe.root_is_link():
                load_manifest(FS_IMPL, safe.root)
        assets, skipped = scan(game_dir, log)
        args.skipped = [list(s) for s in skipped]
        by_rel = {a.rel: a for a in assets}
        views = {r: RungView(game_dir, r, by_rel) for r in RUNGS}
        code = 0
        for r in rungs:
            report, rc = cook_rung(game_dir, r, assets, views, args, log)
            log('')
            out.write(report_text(report, args.dry_run))
            log('')
            code = max(code, rc)
    except UsageError as exc:
        print('zcook: error: %s' % exc, file=sys.stderr)
        return 2
    if args.dry_run:
        log('dry run: nothing was written')
    return code


if __name__ == '__main__':
    sys.exit(main())
