#!/usr/bin/env python3
"""Tests for idscan.py with synthetic paks, wads and maps (no id data)."""
import os
import struct
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import idscan  # noqa: E402

FAILS = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def pak(files):
    body, table, pos = b"", b"", 12
    for name, data in files:
        table += name.encode("latin1").ljust(56, b"\0") + struct.pack("<ii", pos, len(data))
        body += data
        pos += len(data)
    return b"PACK" + struct.pack("<ii", 12 + len(body), len(table)) + body + table


def wad(lumps):
    body, table, pos = b"", b"", 12
    for name, data in lumps:
        table += struct.pack("<iiibbxx", pos, len(data), len(data), 0x42, 0)
        table += name.encode("latin1").ljust(16, b"\0")
        body += data
        pos += len(data)
    return b"WAD2" + struct.pack("<ii", len(lumps), 12 + len(body)) + body + table


def miptex(name, w, h, fill):
    pix = bytes([fill]) * (w * h)
    o0 = 40
    offs = (o0, o0 + w * h, o0 + w * h + w * h // 4, o0 + w * h + w * h // 4 + w * h // 16)
    tail = bytes([fill]) * (w * h // 4 + w * h // 16 + w * h // 64)
    return name.encode("latin1").ljust(16, b"\0") + struct.pack("<II4I", w, h, *offs) + pix + tail


def bsp(textures):
    lump = struct.pack("<i", len(textures))
    offs, data = [], b""
    base = 4 + 4 * len(textures)
    for t in textures:
        offs.append(base + len(data))
        data += t
    lump += struct.pack("<%di" % len(offs), *offs) + data
    header = struct.pack("<i", 29)
    dirs = b""
    start = 4 + 15 * 8
    for i in range(15):
        dirs += struct.pack("<ii", start if i == 2 else 0, len(lump) if i == 2 else 0)
    return header + dirs + lump


def run(argv):
    return idscan.main(argv)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        idd = os.path.join(tmp, "id1")
        os.makedirs(idd)
        idtex = miptex("tech01_1", 16, 16, 7)
        idmap = bsp([idtex, miptex("sky1", 32, 16, 3)])
        idwad = wad([("conchars", b"C" * 128), ("num_0", b"N" * 40)])
        with open(os.path.join(idd, "pak0.pak"), "wb") as fh:
            fh.write(pak([("progs.dat", b"PROGS-ID" * 50), ("gfx.wad", idwad),
                          ("gfx/palette.lmp", bytes(range(256)) * 3), ("maps/e1m1.bsp", idmap),
                          ("empty.txt", b"")]))
        lst = os.path.join(tmp, "hashes.txt")
        check(run(["--make-list", idd, "-o", lst]) == 0, "list is built")
        with open(lst, "rb") as fh:
            raw_lst = fh.read()
        check(b"\r\n" not in raw_lst, "list uses LF line endings")
        with open(lst, encoding="utf-8") as fh:
            txt = fh.read()
        check("PROGS-ID" not in txt and "tech01_1" in txt, "list holds hashes and labels, not data")
        known = idscan.load_list(lst)
        check(sum(k[0] == "tex" for k in known) == 2, "both map textures hashed")
        check(sum(k[0] == "lump" for k in known) == 2, "both wad lumps hashed")
        check(("file", idscan.sha(b"")) not in known, "empty file is not a match key")

        bom_lst = os.path.join(tmp, "hashes_bom_crlf.txt")
        with open(bom_lst, "wb") as fh:
            fh.write(b"\xef\xbb\xbf" + raw_lst.replace(b"\n", b"\r\n"))
        check(idscan.load_list(bom_lst) == known, "list loader handles UTF-8 BOM and CRLF")

        clean = os.path.join(tmp, "clean")
        os.makedirs(clean)
        with open(os.path.join(clean, "progs.dat"), "wb") as fh:
            fh.write(b"PROGS-FREE" * 50)  # same name, different content
        with open(os.path.join(clean, "own.bsp"), "wb") as fh:
            fh.write(bsp([miptex("tech01_1", 16, 16, 9)]))  # id name, own pixels
        with open(os.path.join(clean, "empty.cfg"), "wb"):
            pass
        check(run(["--list", lst, clean]) == 0, "free data with id names passes")
        check(run(["--list", lst, lst]) == 0, "hash list file skips itself")

        dirty = os.path.join(tmp, "dirty")
        os.makedirs(dirty)
        with open(os.path.join(dirty, "renamed.lmp"), "wb") as fh:
            fh.write(bytes(range(256)) * 3)
        check(run(["--list", lst, dirty]) == 1, "renamed id file is found")

        uni = os.path.join(tmp, "uni")
        os.makedirs(uni)
        with open(os.path.join(uni, "caf\u00e9_\u011f.lmp"), "wb") as fh:
            fh.write(bytes(range(256)) * 3)
        check(run(["--list", lst, uni]) == 1, "unicode path is scanned and printed safely")

        d2 = os.path.join(tmp, "d2")
        os.makedirs(d2)
        with open(os.path.join(d2, "test.bsp"), "wb") as fh:
            fh.write(bsp([miptex("my_metal", 16, 16, 7), miptex("ok", 8, 8, 1)]))
        hits = []
        with open(os.path.join(d2, "test.bsp"), "rb") as fh:
            idscan.scan_bytes(fh.read(), "test.bsp", known, hits)
        check(len(hits) == 1 and "my_metal" in hits[0][0], "renamed id texture inside a map is found")

        d3 = os.path.join(tmp, "d3")
        os.makedirs(d3)
        with open(os.path.join(d3, "game.pak"), "wb") as fh:
            fh.write(pak([("gfx.wad", wad([("conchars", b"C" * 128), ("mine", b"M" * 10)])),
                          ("maps/x.bsp", bsp([idtex]))]))
        hits = []
        with open(os.path.join(d3, "game.pak"), "rb") as fh:
            idscan.scan_bytes(fh.read(), "game.pak", known, hits)
        check(len(hits) == 2, "id lump and id texture inside our own pak are found")
        hits = []
        idscan.scan_file(os.path.join(d3, "game.pak"), "game.pak", known, hits)
        check(len(hits) == 2, "streaming scan_file finds lump and texture inside pak")

        zipped = os.path.join(tmp, "release.zip")
        with zipfile.ZipFile(zipped, "w", zipfile.ZIP_DEFLATED) as z:
            z.write(os.path.join(d3, "game.pak"), "base/pak0.pak")
            z.writestr("docs/renamed.txt", bytes(range(256)) * 3)
        hits = []
        idscan.scan_file(zipped, "release.zip", known, hits)
        check(len(hits) == 3, "zip: a renamed id file, and lump and texture inside its pak, are found")

        big_data = b"B" * (idscan.CHUNK_SIZE + 12345)
        big_path = os.path.join(tmp, "big.bin")
        with open(big_path, "wb") as fh:
            fh.write(big_data)
        hits = []
        idscan.scan_file(big_path, "big.bin", {("file", idscan.sha(big_data)): "big"}, hits)
        check(len(hits) == 1, "multi-chunk file is streamed and matched")

        bad = os.path.join(tmp, "bad")
        os.makedirs(bad)
        with open(os.path.join(bad, "trunc.pak"), "wb") as fh:
            fh.write(b"PACK" + struct.pack("<ii", 9999, 64))
        with open(os.path.join(bad, "trunc.bsp"), "wb") as fh:
            fh.write(struct.pack("<i", 29) + b"\xff" * 200)
        with open(os.path.join(bad, "loop.pak"), "wb") as fh:
            fh.write(b"PACK" + struct.pack("<ii", 12, 64) + b"self.pak".ljust(56, b"\0") + struct.pack("<ii", 0, 76))
        check(run(["--list", lst, bad]) == 0, "broken containers do not crash")
        check(run(["--list", os.path.join(tmp, "missing.txt"), clean]) == 2, "missing list returns 2")

    print("\n%d failure(s)" % len(FAILS))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
