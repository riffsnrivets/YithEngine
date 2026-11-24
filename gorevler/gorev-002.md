---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/team/ZSKEL_SPEC.md; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero/progs/v_shot.blend; C:/Quake Zero/zero/progs/v_shot_texture.png; C:/Q zero notes/Quake Zero Notes/Tactical Pistol (.45 ACP).md; C:/Q zero notes/Quake Zero Notes/attachments/guncel_oyun_ici_gorunum.png; C:/Quake Zero/zero_engine/src/sdk/example_lua/scripts/server/weapons_pistol.lua; C:/Quake Zero/zero_engine/team/X_antigravity/build_weapons_skel.py
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X1: iskeletli tabanca görünüş modeli (IQM)

## Hedef
Zero Engine'in Lua tabancası birinci şahıs görünüş modeli olarak iskeletli IQM + `.zsk` + PNG istiyor.
Oyunda şu an yer tutucu olarak eski MDL duruyor (`baglam/v_shot.blend`: kadın operatif eli + .45
tabanca, 7 pozluk kare animasyonu): animasyonsuz, sessiz, namlu ışıksız. Bu modelin kemikli,
ara değerlenen sekanslı ve olaylı sürümünü üret. Görünüş ve ekran yerleşimi Emre'nin onayladığı
MDL ile aynı kalsın. Baltayı bu görevde yapma (ayrı görev).

- Format: `baglam/ZSKEL_SPEC.md` (.zsk). Çalışan örnek hat: `baglam/soldier/` (Blender → IQM + .zsk +
  PNG; `zero_export_skel.py` dışa aktarıcı, `iqm_check.py` doğrulayıcı, `create_soldier.py` üretici,
  `NOTLAR.md`). Bu hattı kullan.
- Tasarım ve korunacaklar: `baglam/Tactical Pistol (.45 ACP).md`. Oyun içi görünüm: `baglam/guncel_oyun_ici_gorunum.png`.
- Oyun değerleri: `baglam/weapons_pistol.lua`. Motor sekansları **adıyla** çağırır, süreleri buradan alır.
- İsteğe bağlı: `baglam/build_weapons_skel.py`, başka bir işçinin yarım bıraktığı deneme. İşine yararsa
  kullan, zorunlu değil.

**Blender:** `C:\Program Files\Blender Foundation\Blender 5.2\blender.exe`, yalnızca arka planda (`-b`) ve
`--factory-startup` ile. Kum havuzu yalnızca bu klasöre yazmana izin verir: Blender'ı çalıştırmadan önce
`TEMP` ve `TMP` ortam değişkenlerini bu klasörün içindeki bir alt klasöre yönlendir (ör. `build\tmp`).
Önizlemeler için Workbench motoru yeterli. Motor exe'sini çalıştırma; oyun içi testi yönetici yapar.

## Kabul kriterleri
1. Teslim: `out/models/v_pistol.iqm`, `out/models/v_pistol.png`, `out/models/v_pistol.zsk`.
2. `iqm_check.py` doğrulaması hatasız; tam çıktı `out/dogrulama.txt`.
3. Sekanslar ve süreleri (±0,05 s): `draw` 0,35 · `idle` döngü, 2–3 s, hafif nefes salınımı · `fire` 0,25 ·
   `reload` 1,6 (şarjör çıkar/girer) · `holster` 0,25. İsteğe bağlı: `fire_last`, `idle_empty`, `reload_empty`.
4. `.zsk` olayları, motorun tanıdığı biçimde (`sound <dosya>` ve `muzzleflash`): `fire` ilk karesinde
   `muzzleflash` ve `sound weapons/pistol_fire.wav`; `reload`'da `sound weapons/pistol_magout.wav` ve
   `sound weapons/pistol_magin.wav`; `draw`'da `sound weapons/pistol_slide.wav`. Ses dosyalarını üretme, var.
5. Ataşmanlar: `muzzle` (namlu ucu, ±0,5 birim) ve `eject` (kovan çıkışı). Konumlar `NOTLAR.md`'de sayıyla.
6. Bütçe: ≤ 1.200 üçgen, ≤ 24 kemik, doku 256×256 PNG.
7. Ekran yerleşimi: Quake görünüş modeli koordinatı (orijin göz, +X ileri, +Y sol, +Z yukarı).
   `out/preview/pistol_yerlesim.png`: 90° FOV, gözden bakış; yeni modelin `idle` pozu ile eski MDL'nin
   0. karesi yan yana. İki ekran kutusunun (bounding box) piksel farkı NOTLAR'da.
8. Her sekansta el–silah kesişimi 0 (ölç, nasıl ölçtüğünü yaz); tablo NOTLAR'da.
9. Korunacak tasarım, `out/preview/` görüntülerinde görünür: kısa tırnaklar, kavisli tetik, `fire`'da el ve
   silah birlikte geri teper ve sürgü geri gelir. En az: `idle`, `fire` tepe karesi, `reload` orta karesi.
10. `NOTLAR.md`: sekans tablosu (kare, fps, süre), olaylar, ataşman konumları, üçgen/kemik sayısı,
    yeniden üretme komutları (tek komutla baştan üretilebilmeli).

## Kapsam
- Dokunma: çalışma klasörü dışındaki hiçbir şey; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların model, doku, ses dosyalarından parça alınmaz. Half-Life/Valve
  kodu yok. Temel `baglam/v_shot.blend` (Emre'nin özgün işi).
