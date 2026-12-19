#!/usr/bin/env python3
"""Örnek Lua oyunundan bağımsız bir oyun klasörü oluşturur."""

import argparse
import os
from pathlib import Path
import re
import shutil
import sys


ROOT = Path(__file__).resolve().parent.parent
RESERVED = {"id1", "qzero", "zbase", "con", "prn", "aux", "nul"}
RESERVED.update(f"{prefix}{number}" for prefix in ("com", "lpt")
                for number in range(1, 10))


class Parser(argparse.ArgumentParser):
    def error(self, message):
        self.exit(2, "Hata: Geçersiz veya eksik seçenek. Kullanım: "
                  "yeni_oyun.py <ad> [--hedef <klasör>]\n")


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    parser = Parser(description=__doc__)
    parser.add_argument("ad", help="Küçük harf, rakam, alt çizgi veya tire içeren oyun adı")
    parser.add_argument("--hedef", type=Path, default=ROOT.parent.parent,
                        metavar="klasör", help="Oyun klasörünün oluşturulacağı dizin")
    args = parser.parse_args(argv)

    if not re.fullmatch(r"[a-z0-9_-]+", args.ad):
        print("Hata: Ad yalnız küçük harf, rakam, _ ve - içerebilir.", file=sys.stderr)
        return 1
    if args.ad in RESERVED:
        print("Hata: Bu ad ayrılmıştır.", file=sys.stderr)
        return 1

    created = False
    destination = None
    try:
        target = args.hedef.resolve()
        destination = target / args.ad
        if os.path.lexists(destination):
            print("Hata: Bu adla bir dosya veya klasör zaten var.", file=sys.stderr)
            return 1
        if destination.resolve().parent != target:
            print("Hata: Oyun klasörü hedefin dışında olamaz.", file=sys.stderr)
            return 1

        example = ROOT / "sdk" / "example_lua"
        models = [ROOT / "tools" / "iqm" / folder / (name + suffix)
                  for folder, name in (("", "robot"), ("soldier", "soldier"))
                  for suffix in (".iqm", ".zsk", ".png")]
        if not example.is_dir() or any(not model.is_file() for model in models):
            print("Hata: Örnek oyun veya model dosyaları eksik.", file=sys.stderr)
            return 1

        target.mkdir(exist_ok=True)
        destination.mkdir()
        created = True
        shutil.copytree(example, destination, dirs_exist_ok=True)
        model_target = destination / "models"
        model_target.mkdir(exist_ok=True)
        for model in models:
            shutil.copy2(model, model_target / model.name)
    except (OSError, RuntimeError) as exc:
        if created:
            try:
                shutil.rmtree(destination)
            except OSError:
                print("Hata: Yarım kalan oyun klasörü temizlenemedi.", file=sys.stderr)
        print(f"Hata: Oyun oluşturulamadı ({exc}).", file=sys.stderr)
        return 1

    print(f"Oyun oluşturuldu: {destination}")
    print(f"Çalıştırma klasörü: {target}")
    print(f"yith.exe -game {args.ad}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
