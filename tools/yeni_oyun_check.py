#!/usr/bin/env python3
"""yeni_oyun_check: tools/yeni_oyun.py must make a complete, safe copy of the example game.
Exit 0 = ok, 1 = problems.   py -3 tools/yeni_oyun_check.py"""
import os, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "yeni_oyun.py")
EX = os.path.join(ROOT, "sdk", "example_lua")

def run(*a):
    return subprocess.run([sys.executable, TOOL, *a], capture_output=True, encoding="utf-8", cwd=ROOT)

def main():
    bad = []
    if not os.path.exists(TOOL):
        print("yeni_oyun.py yok"); return 1
    with tempfile.TemporaryDirectory() as t:
        r = run("deneme_oyun", "--hedef", t)
        g = os.path.join(t, "deneme_oyun")
        if r.returncode != 0 or not os.path.isdir(g):
            bad.append("olusturma basarisiz: %s %s" % (r.returncode, (r.stdout + r.stderr)[-300:]))
        else:
            for root, _, files in os.walk(EX):
                for f in files:
                    rel = os.path.relpath(os.path.join(root, f), EX)
                    if not os.path.exists(os.path.join(g, rel)):
                        bad.append("kopyada eksik: " + rel)
            for m in ("robot.iqm", "robot.zsk", "soldier.iqm", "soldier.zsk"):
                if not os.path.exists(os.path.join(g, "models", m)):
                    bad.append("dusman modeli eksik: models/" + m)
            if "-game deneme_oyun" not in r.stdout:
                bad.append("calistirma komutu (-game deneme_oyun) yazilmadi")
            if run("deneme_oyun", "--hedef", t).returncode == 0:
                bad.append("var olan klasorun ustune yazdi")
        for name in ("../kacak", "id1", "qzero", "zbase", "a b", ""):
            if run(name, "--hedef", t).returncode == 0:
                bad.append("gecersiz ad kabul edildi: %r" % name)
        if os.path.exists(os.path.join(os.path.dirname(t), "kacak")):
            bad.append("hedefin disina yazdi")
    for b in bad:
        print("YENI_OYUN: " + b)
    print("yeni_oyun_check: %d sorun" % len(bad))
    return 1 if bad else 0

if __name__ == "__main__":
    sys.exit(main())
