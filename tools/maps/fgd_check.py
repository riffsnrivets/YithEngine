#!/usr/bin/env python3
"""fgd_check: the TrenchBroom setup must cover our maps and parse.

Checks tools/maps/trenchbroom/ZeroEngine/: GameConfig.cfg is valid JSON
(after // comments are removed) and names zero.fgd; zero.fgd has balanced
brackets, every class has a name, and every classname used in the .map
sources under tools/maps/ has a PointClass or SolidClass entry.
Exit 0 = ok, 1 = problems, 2 = files missing.
    py -3 tools/maps/fgd_check.py
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CLASS = re.compile(r'@(PointClass|SolidClass|BaseClass)\b[^=]*=\s*([A-Za-z0-9_]+)')
USED = re.compile(r'"classname"\s+"([^"]+)"')


def strip_comments(text):
    out = []
    for line in text.splitlines():
        cut, q = len(line), False
        for i, ch in enumerate(line):
            if ch == '"' and (i == 0 or line[i - 1] != "\\"):
                q = not q
            elif not q and line.startswith("//", i):
                cut = i
                break
        out.append(line[:cut])
    return "\n".join(out)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    maps = argv[0] if argv else HERE
    tb = os.path.join(maps, "trenchbroom", "ZeroEngine")
    cfg, fgd = os.path.join(tb, "GameConfig.cfg"), os.path.join(tb, "zero.fgd")
    for p in (cfg, fgd):
        if not os.path.exists(p):
            print("fgd_check: %s yok" % p)
            return 2
    problems = []
    try:
        conf = json.loads(strip_comments(open(cfg, encoding="utf-8").read()))
        if "zero.fgd" not in json.dumps(conf):
            problems.append("GameConfig.cfg zero.fgd'yi anmiyor")
    except ValueError as e:
        problems.append("GameConfig.cfg JSON degil: %s" % e)
    text = open(fgd, encoding="utf-8").read()
    body = strip_comments(text)
    for o, c in ("[]", "()"):
        if body.count(o) != body.count(c):
            problems.append("zero.fgd parantez dengesiz: %s%s" % (o, c))
    if body.count('"') % 2:
        problems.append("zero.fgd tirnak sayisi tek")
    heads = len(re.findall(r'@(PointClass|SolidClass|BaseClass)\b', body))
    classes = CLASS.findall(body)
    if heads != len(classes):
        problems.append("adsiz sinif var (%d baslik, %d ad)" % (heads, len(classes)))
    placeable = {n for k, n in classes if k != "BaseClass"}
    used = set()
    for root, _, files in os.walk(maps):
        for f in files:
            if f.lower().endswith(".map"):
                used |= set(USED.findall(open(os.path.join(root, f), encoding="latin1").read()))
    for n in sorted(used - placeable):
        problems.append("haritada var, FGD'de yok: %s" % n)
    for p in problems:
        print("FGD: " + p)
    print("fgd_check: %d sinif, haritalarda %d sinif, %d sorun" % (len(placeable), len(used), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
