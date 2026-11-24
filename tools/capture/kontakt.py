#!/usr/bin/env python3
"""z_capture kayıtlarından kontakt sayfası: bir kaydın karelerini numaralı ızgaraya dizer.

  python kontakt.py "C:/Quake Zero/qzero/capture" [--en 320] [--sutun 6] [--kirp x0,y0,x1,y1]

capture/<ad>_NNNN.png dosyalarını <ad> önekine göre gruplar ve her grup için capture/<ad>_kontakt.png yazar
(çok kare varsa _kontakt_2.png, _3 ...; sayfa başına en fazla 48 kare). --kirp oranla verilir (0..1),
ör. görünüş modeli için sağ alt çeyrek: --kirp 0.4,0.4,1,1.
"""

import argparse
import re
import sys
from collections import defaultdict
from pathlib import Path

from PIL import Image, ImageDraw

SAYFA = 48


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("klasor")
    p.add_argument("--en", type=int, default=320, help="her karenin kontakt genişliği (piksel)")
    p.add_argument("--sutun", type=int, default=6)
    p.add_argument("--kirp", help="x0,y0,x1,y1 oranları (0..1)")
    args = p.parse_args()

    klasor = Path(args.klasor)
    gruplar = defaultdict(list)
    for y in sorted(klasor.glob("*.png")):
        m = re.fullmatch(r"(.+)_(\d{4})", y.stem)
        if m and not y.stem.endswith("_kontakt"):
            gruplar[m.group(1)].append((int(m.group(2)), y))
    if not gruplar:
        sys.exit(f"Kayıt yok: {klasor}")
    kirp = [float(v) for v in args.kirp.split(",")] if args.kirp else None

    for ad, kareler in sorted(gruplar.items()):
        for eski in klasor.glob(f"{ad}_kontakt*.png"):
            eski.unlink()
        for sayfa in range(0, len(kareler), SAYFA):
            parca = kareler[sayfa:sayfa + SAYFA]
            ornek = Image.open(parca[0][1])
            w, h = ornek.size
            kutu = (int(kirp[0] * w), int(kirp[1] * h), int(kirp[2] * w), int(kirp[3] * h)) if kirp else (0, 0, w, h)
            kw = args.en
            kh = round(kw * (kutu[3] - kutu[1]) / (kutu[2] - kutu[0]))
            satir = (len(parca) + args.sutun - 1) // args.sutun
            sayfa_img = Image.new("RGB", (args.sutun * kw, satir * kh), (40, 0, 40))
            ciz = ImageDraw.Draw(sayfa_img)
            for i, (no, yol) in enumerate(parca):
                kare = Image.open(yol).convert("RGB").crop(kutu).resize((kw, kh), Image.LANCZOS)
                x, y = (i % args.sutun) * kw, (i // args.sutun) * kh
                sayfa_img.paste(kare, (x, y))
                ciz.rectangle((x, y, x + 34, y + 14), fill=(0, 0, 0))
                ciz.text((x + 3, y + 2), f"{no:03d}", fill=(255, 255, 0))
            ek = "" if sayfa == 0 else f"_{sayfa // SAYFA + 1}"
            hedef = klasor / f"{ad}_kontakt{ek}.png"
            sayfa_img.save(hedef)
            print(f"{hedef}  ({len(parca)} kare)")


if __name__ == "__main__":
    main()
