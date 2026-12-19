#!/usr/bin/env python3
"""idscan: find id Software data in the repository or a release folder.

The check is by content, not by name: LibreQuake and other free data sets
reuse id's file names (progs.dat, gfx.wad, maps/e1m1.bsp), so a name list
would flag them and miss a renamed id file.

  Build the list once, from your own copy of Quake (only hashes are written,
  no id data):
      py -3 tools/idscan.py --make-list "C:\\Quake Zero\\id1" -o tools/idscan_hashes.txt

  Scan (default: every file git tracks or would add; exit code 1 on any hit):
      py -3 tools/idscan.py
      py -3 tools/idscan.py --list tools/idscan_hashes.txt path/to/release

What is hashed: every file inside the id paks; every lump of gfx.wad; the
pixels of every texture embedded in an id map (name-independent, so a
renamed texture is still found). What is scanned: plain files, .pak
entries, .zip entries, WAD2 lumps and textures embedded in .bsp files,
recursively. A scan also uses idscan_turetilmis.txt: files made from id data
by us (simplified models), which must not be released either. The one id file
a release may contain is in idscan_istisna.txt, which only paketle.py reads.
"""
import argparse
import hashlib
import io
import os
import struct
import subprocess
import sys
import zipfile

LISTS = ("idscan_hashes.txt", "idscan_turetilmis.txt")
KINDS = ("file", "lump", "tex")
CHUNK_SIZE = 1024 * 1024
MAX_DEPTH = 16
ZIP_MAGIC = b"PK\x03\x04"
BSP_MAGICS = (b"\x1d\x00\x00\x00", b"BSP2", b"2PSB")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def _safe_print(msg):
    try:
        print(msg)
    except UnicodeEncodeError:
        enc = getattr(sys.stdout, "encoding", None) or "ascii"
        print(msg.encode(enc, "replace").decode(enc, "replace"))


def _norm_path(path):
    return os.path.normcase(os.path.abspath(path))


def _display_path(path):
    try:
        return os.path.relpath(path)
    except ValueError:
        return os.path.abspath(path)


# --- container readers -------------------------------------------------------

def pak_entries(data):
    """Yield (name, bytes) for a Quake PACK file; nothing if not a pak."""
    if len(data) < 12 or data[:4] != b"PACK":
        return
    off, size = struct.unpack("<ii", data[4:12])
    if off < 0 or size < 0 or off + size > len(data):
        return
    for i in range(size // 64):
        e = data[off + i * 64: off + i * 64 + 64]
        name = e[:56].split(b"\0", 1)[0].decode("latin1")
        pos, ln = struct.unpack("<ii", e[56:64])
        if 0 <= pos and 0 <= ln and pos + ln <= len(data):
            yield name, data[pos:pos + ln]


def zip_entries(data):
    """Yield (name, bytes) for a zip; a damaged or locked one raises, it must not pass as clean."""
    if data[:4] != ZIP_MAGIC:
        return
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for info in z.infolist():
            if not info.is_dir():
                yield info.filename, z.read(info)


def wad_lumps(data):
    """Yield (name, bytes) for a WAD2 file."""
    if len(data) < 12 or data[:4] != b"WAD2":
        return
    n, off = struct.unpack("<ii", data[4:12])
    if n < 0 or off < 0 or off + n * 32 > len(data):
        return
    for i in range(n):
        e = data[off + i * 32: off + i * 32 + 32]
        pos, disk = struct.unpack("<ii", e[:8])
        name = e[16:32].split(b"\0", 1)[0].decode("latin1").lower()
        if 0 <= pos and 0 <= disk and pos + disk <= len(data):
            yield name, data[pos:pos + disk]


def miptex_key(tex):
    """Hash of a miptex's size and full-size pixels, ignoring its name."""
    if len(tex) < 40:
        return None
    w, h, o0 = struct.unpack("<III", tex[16:28])
    if not (0 < w <= 4096 and 0 < h <= 4096) or o0 == 0 or o0 + w * h > len(tex):
        return None
    hasher = hashlib.sha256()
    hasher.update(struct.pack("<II", w, h))
    hasher.update(tex[o0:o0 + w * h])
    return hasher.hexdigest()


def bsp_textures(data):
    """Yield (name, key) for textures embedded in a Quake BSP (v29, BSP2)."""
    if len(data) < 124:
        return
    mv = memoryview(data)
    if bytes(mv[:4]) not in BSP_MAGICS:
        return
    toff, tlen = struct.unpack("<ii", mv[4 + 2 * 8: 4 + 2 * 8 + 8])
    if toff <= 0 or tlen < 4 or toff + tlen > len(mv):
        return
    lump = mv[toff:toff + tlen]
    n = struct.unpack("<i", lump[:4])[0]
    if n < 0 or 4 + 4 * n > len(lump):
        return
    for o in struct.unpack("<%di" % n, lump[4:4 + 4 * n]):
        if o < 0 or o + 40 > len(lump):
            continue
        tex = lump[o:]
        name = bytes(tex[:16]).split(b"\0", 1)[0].decode("latin1")
        key = miptex_key(tex)
        if key:
            yield name, key


def _read_exact(fh, pos, size):
    fh.seek(pos)
    return fh.read(size)


def _sha_range(fh, pos, length):
    fh.seek(pos)
    hasher = hashlib.sha256()
    magic = b""
    rem = length
    while rem > 0:
        buf = fh.read(min(CHUNK_SIZE, rem))
        if not buf:
            break
        if len(magic) < 4:
            magic += buf[:4 - len(magic)]
        hasher.update(buf)
        rem -= len(buf)
    return hasher.hexdigest(), magic


def _iter_pak_ranges(fh, base, length):
    if length < 12:
        return
    hdr = _read_exact(fh, base, 12)
    if len(hdr) < 12 or hdr[:4] != b"PACK":
        return
    off, size = struct.unpack("<ii", hdr[4:12])
    if off < 0 or size < 0 or off + size > length:
        return
    count = size // 64
    table_pos = base + off
    batch = 1024
    for start in range(0, count, batch):
        cnt = min(batch, count - start)
        raw = _read_exact(fh, table_pos + start * 64, cnt * 64)
        for i in range(len(raw) // 64):
            e = raw[i * 64: i * 64 + 64]
            name = e[:56].split(b"\0", 1)[0].decode("latin1")
            pos, ln = struct.unpack("<ii", e[56:64])
            if 0 <= pos and 0 <= ln and pos + ln <= length:
                yield name, base + pos, ln


def _iter_wad_ranges(fh, base, length):
    if length < 12:
        return
    hdr = _read_exact(fh, base, 12)
    if len(hdr) < 12 or hdr[:4] != b"WAD2":
        return
    n, off = struct.unpack("<ii", hdr[4:12])
    if n < 0 or off < 0 or off + n * 32 > length:
        return
    table_pos = base + off
    batch = 2048
    for start in range(0, n, batch):
        cnt = min(batch, n - start)
        raw = _read_exact(fh, table_pos + start * 32, cnt * 32)
        for i in range(len(raw) // 32):
            e = raw[i * 32: i * 32 + 32]
            pos, disk = struct.unpack("<ii", e[:8])
            name = e[16:32].split(b"\0", 1)[0].decode("latin1").lower()
            if 0 <= pos and 0 <= disk and pos + disk <= length:
                yield name, base + pos, disk


def _iter_bsp_textures(fh, base, length):
    if length < 124:
        return
    hdr = _read_exact(fh, base, 28)
    if len(hdr) < 28 or hdr[:4] not in BSP_MAGICS:
        return
    toff, tlen = struct.unpack("<ii", hdr[4 + 2 * 8: 4 + 2 * 8 + 8])
    if toff <= 0 or tlen < 4 or toff + tlen > length:
        return
    lump_pos = base + toff
    raw_n = _read_exact(fh, lump_pos, 4)
    if len(raw_n) < 4:
        return
    n = struct.unpack("<i", raw_n)[0]
    if n < 0 or 4 + 4 * n > tlen:
        return
    batch = 16384
    for start in range(0, n, batch):
        cnt = min(batch, n - start)
        raw_offs = _read_exact(fh, lump_pos + 4 + start * 4, cnt * 4)
        if len(raw_offs) < cnt * 4:
            break
        for o in struct.unpack("<%di" % cnt, raw_offs):
            if o < 0 or o + 40 > tlen:
                continue
            thdr = _read_exact(fh, lump_pos + o, 40)
            if len(thdr) < 40:
                continue
            w, h, o0 = struct.unpack("<III", thdr[16:28])
            if not (0 < w <= 4096 and 0 < h <= 4096) or o0 == 0 or o + o0 + w * h > tlen:
                continue
            name = thdr[:16].split(b"\0", 1)[0].decode("latin1")
            pix = _read_exact(fh, lump_pos + o + o0, w * h)
            if len(pix) != w * h:
                continue
            hasher = hashlib.sha256()
            hasher.update(struct.pack("<II", w, h))
            hasher.update(pix)
            yield name, hasher.hexdigest()


# --- list building -----------------------------------------------------------

def collect(data, label, out, _depth=0):
    """Add every hash found in data (and nested containers) to out."""
    if _depth > MAX_DEPTH:
        return
    out.setdefault(("file", sha(data)), label)
    for name, sub in pak_entries(data):
        collect(sub, label + ":" + name, out, _depth + 1)
    for name, sub in wad_lumps(data):
        out.setdefault(("lump", sha(sub)), label + ":" + name)
    for name, key in bsp_textures(data):
        out.setdefault(("tex", key), label + ":" + name)


def _collect_range(fh, base, length, label, out, _depth=0):
    if _depth > MAX_DEPTH:
        return
    h, magic = _sha_range(fh, base, length)
    out.setdefault(("file", h), label)
    if magic == b"PACK":
        for name, sub_pos, sub_len in _iter_pak_ranges(fh, base, length):
            _collect_range(fh, sub_pos, sub_len, label + ":" + name, out, _depth + 1)
    elif magic == b"WAD2":
        for name, sub_pos, sub_len in _iter_wad_ranges(fh, base, length):
            lh, _ = _sha_range(fh, sub_pos, sub_len)
            out.setdefault(("lump", lh), label + ":" + name)
    elif magic in BSP_MAGICS:
        for name, key in _iter_bsp_textures(fh, base, length):
            out.setdefault(("tex", key), label + ":" + name)


def make_list(src, dest):
    out = {}
    paks = []
    for root, dirs, files in os.walk(src):
        dirs.sort()
        for f in sorted(files):
            if f.lower().endswith(".pak"):
                paks.append(os.path.join(root, f))
    if not paks:
        sys.exit("no .pak files under %s" % src)
    for p in paks:
        with open(p, "rb") as fh:
            size = os.fstat(fh.fileno()).st_size
            for name, sub_pos, sub_len in _iter_pak_ranges(fh, 0, size):
                _collect_range(fh, sub_pos, sub_len, name, out)
    tiny = [k for k in out if k[0] != "tex" and k[1] == sha(b"")]
    for k in tiny:
        del out[k]
    with open(dest, "w", encoding="ascii", newline="\n") as fh:
        fh.write("# idscan list: hashes of id Software data, no id content.\n")
        fh.write("# kind sha256 example-source\n")
        for (kind, h), label in sorted(out.items()):
            safe = label.replace("\r", "?").replace("\n", "?").encode("ascii", "replace").decode("ascii")
            fh.write("%s %s %s\n" % (kind, h, safe))
    _safe_print("wrote %d hashes from %d pak(s) to %s" % (len(out), len(paks), dest))


def load_list(path):
    known = {}
    with open(path, encoding="utf-8-sig") as fh:
        for line in fh:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(" ", 2)
            if len(parts) < 2:
                continue
            kind, h, label = (parts + [""])[:3]
            if kind in KINDS:
                known[(kind, h)] = label
    return known


# --- scanning ----------------------------------------------------------------

def scan_bytes(data, label, known, hits, _depth=0):
    if _depth > MAX_DEPTH:
        return
    k = ("file", sha(data))
    if k in known:
        hits.append((label, known[k]))
        return
    for entries in (pak_entries, zip_entries):
        for name, sub in entries(data):
            scan_bytes(sub, label + ":" + name, known, hits, _depth + 1)
    for name, sub in wad_lumps(data):
        k = ("lump", sha(sub))
        if k in known:
            hits.append((label + ":" + name, known[k]))
    for name, key in bsp_textures(data):
        k = ("tex", key)
        if k in known:
            hits.append((label + ":texture " + name, known[k]))


def _scan_range(fh, base, length, label, known, hits, _depth=0):
    if _depth > MAX_DEPTH:
        return
    h, magic = _sha_range(fh, base, length)
    k = ("file", h)
    if k in known:
        hits.append((label, known[k]))
        return
    if magic == b"PACK":
        for name, sub_pos, sub_len in _iter_pak_ranges(fh, base, length):
            _scan_range(fh, sub_pos, sub_len, label + ":" + name, known, hits, _depth + 1)
    elif magic == ZIP_MAGIC:
        for name, sub in zip_entries(_read_exact(fh, base, length)):
            scan_bytes(sub, label + ":" + name, known, hits, _depth + 1)
    elif magic == b"WAD2":
        for name, sub_pos, sub_len in _iter_wad_ranges(fh, base, length):
            lh, _ = _sha_range(fh, sub_pos, sub_len)
            k = ("lump", lh)
            if k in known:
                hits.append((label + ":" + name, known[k]))
    elif magic in BSP_MAGICS:
        for name, key in _iter_bsp_textures(fh, base, length):
            k = ("tex", key)
            if k in known:
                hits.append((label + ":texture " + name, known[k]))


def scan_file(path, label, known, hits):
    with open(path, "rb") as fh:
        size = os.fstat(fh.fileno()).st_size
        _scan_range(fh, 0, size, label, known, hits)


def tracked_files(root):
    # new files too: the gate runs before the commit that adds them
    out = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=root,
                         capture_output=True, check=True).stdout
    return [os.path.normpath(os.path.join(root, p))
            for p in out.decode("utf-8").split("\0") if p]


def walk(paths):
    for p in paths:
        if os.path.isdir(p):
            for root, dirs, files in os.walk(p):
                dirs[:] = sorted(d for d in dirs if d != ".git")
                for f in sorted(files):
                    yield os.path.join(root, f)
        else:
            yield p


def main(argv=None):
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("paths", nargs="*", help="files or folders (default: the repository, without ignored files)")
    ap.add_argument("--list", default=os.path.join(here, LISTS[0]))
    ap.add_argument("--make-list", metavar="ID1_DIR")
    ap.add_argument("-o", "--output", default=None)
    a = ap.parse_args(argv)

    if a.make_list:
        make_list(a.make_list, a.output or a.list)
        return 0
    if not os.path.exists(a.list):
        _safe_print("idscan: no hash list at %s; build it once with --make-list" % a.list)
        return 2
    derived = os.path.join(here, LISTS[1])
    known = {**load_list(derived), **load_list(a.list)}
    files = list(walk(a.paths)) if a.paths else tracked_files(os.path.dirname(here))
    me = {_norm_path(a.list), _norm_path(derived)}
    hits = []
    for f in files:
        if _norm_path(f) in me or not os.path.isfile(f):
            continue
        scan_file(f, _display_path(f), known, hits)
    for where, what in hits:
        _safe_print("ID DATA: %s  (= %s)" % (where, what))
    _safe_print("idscan: %d file(s), %d known hash(es), %d hit(s)" % (len(files), len(known), len(hits)))
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
