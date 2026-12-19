#!/usr/bin/env python3
"""kilavuz_check: sdk/ILK_OYUN.md must only name real API entries and real files.
Exit 0 = ok, 1 = problems, 2 = missing.   py -3 tools/kilavuz_check.py"""
import glob, os, re, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import api_check  # noqa: E402

def main():
    doc = os.path.join(ROOT, "sdk", "ILK_OYUN.md")
    if not os.path.exists(doc):
        print("kilavuz_check: sdk/ILK_OYUN.md yok"); return 2
    text = open(doc, encoding="utf-8").read()
    funcs, hooks = api_check.engine_api(ROOT)
    bad = []
    for t, n in set(api_check.DOCREF.findall(text)):
        if (t == "engine" and n not in funcs) or (t == "game" and n not in hooks):
            bad.append("motorda yok: %s.%s" % (t, n))
    for p in set(re.findall(r'`((?:sdk|tools)/[^`\s]+)`', text)):
        if not glob.glob(os.path.join(ROOT, p.rstrip("/"))):
            bad.append("dosya yok: " + p)
    if "tools/yeni_oyun.py" not in text:
        bad.append("tools/yeni_oyun.py anilmiyor")
    n = text.count("\n")
    if not 60 <= n <= 260:
        bad.append("uzunluk %d satir (60-260 olmali)" % n)
    for b in bad:
        print("KILAVUZ: " + b)
    print("kilavuz_check: %d sorun" % len(bad))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
