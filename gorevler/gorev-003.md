---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/build_pistol.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/verify_export.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/build.ps1; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/NOTLAR.md; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/build; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero_engine/src/tools/iqm/inceleme; C:/Quake Zero/zero_engine/team/ZSKEL_SPEC.md; C:/Quake Zero/zero/progs/v_shot.blend; C:/Quake Zero/zero/progs/v_shot.mdl; C:/Quake Zero/zero/progs/v_shot_texture.png; C:/Q zero notes/Quake Zero Notes/Tactical Pistol (.45 ACP).md; C:/Quake Zero/zero_engine/src/sdk/example_lua/scripts/server/weapons_pistol.lua; C:/Quake Zero/qzero/spasm0003.png
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X1b: tabanca düzeltmeleri

## Bağlam
gorev-002'de üretilen `v_pistol.iqm` incelemeden geçti ama Emre oyunda denedi ve beğenmedi. Senin önceki hattın
`baglam/build_pistol.py`, `verify_export.py`, `build.ps1`, `NOTLAR.md`, `build/` (inceleme betikleri). Kaynak
`baglam/v_shot.blend`, eski oyun modeli `baglam/v_shot.mdl`. Hattı buraya kopyalayıp düzelt; teslim yine
`out/models/v_pistol.iqm/.png/.zsk`. Blender kuralları aynı (`-b --factory-startup`, TEMP/TMP klasör içinde,
küçük resim kapalı). Günlükleri UTF-8 yaz (`Tee-Object` UTF-16 yazıyor; `Out-File -Encoding utf8` kullan).

Emre'nin oyun içi gözlemleri ve bizim ölçümümüz:
- Kabza %40 inceltilmiş (`build_pistol.py`'de X/Y 0,60): "göze çok batıyor". Kabul edilmiyor.
- Başparmak eski modelde gövdenin sol yanını kapatıyordu; yeni modelde neredeyse kaybolmuş.
- `idle` salınımı 0,035 birim: görünmüyor.
- `fire`: geri tepme oyunda fark edilmiyor (bilek 0,67 birim, sürgü 1,19).
- `reload`: şarjör göz kamerasında ekran dışında kalıyor, "belli belirsiz".
- Oyunda sürgünün oyuncuya bakan arka ucu kopuk görünüyor (`baglam/spasm0003.png`, sağ alttaki tabanca).
  Önizlemelerin Blender sahnesinden çizildiği için bu hiç görülmemişti.

## Kabul kriterleri
1. Kabza ölçüsü kaynakla aynı (`v_shot.blend`'deki kabza köşe kutusu, ±0,02 birim); el–silah kesişimi yine 0,
   ama yalnızca parmak/avuç/başparmak pozuyla çözülmüş. Ölçüm ve yöntem NOTLAR'da.
2. Başparmak kaynaktaki gibi gövdenin sol yanında görünür (`out/preview/` göz ve yan görüntülerinde).
3. `idle`: döngü 2–3 s; en büyük kayma 0,25–0,6 birim ve en büyük dönme 0,8–2° (nefes); döngü dikişsiz
   (ilk ve son poz farkı < 0,01).
4. `fire` (0,25 s): tepe karede bilek en az 4° yukarı ve en az 0,7 birim geri; sürgü en az 1,2 birim geri;
   0,25 s içinde dinlenme pozuna döner. (Eski MDL: −4,2°, 0,7 geri, sürgü 1,25.)
5. `reload` (1,6 s): orta karede şarjör göz kamerasının (90° FOV, orijin) görüş alanı içinde; bunun için silah
   ve bilek eğilebilir. `out/preview/iqm_reload_goz.png` bunu gösterir.
6. **IQM'den görsel kontrol:** `baglam/inceleme/` araçlarıyla (`iqm2obj.py` + `render_culled.py`, arka yüzler
   atılarak) teslim IQM'sinden `idle`, `fire` tepe, `reload` orta karelerini ve göz-yakın sürgü görünüşünü
   çiz; kaynak .blend ile yan yana `out/preview/iqm_*.png`. Sürgünün arka plakası ve nişangah noktaları tam,
   eksik yüz yok. Eş düzlemli üst üste binen yüzey çiftleri (z-fighting riski) say, varsa gider; NOTLAR'da yaz.
7. Değişmeyenler: sekans adları ve süreleri (`draw` 0,35 · `fire` 0,25 · `reload` 1,6 · `holster` 0,25),
   `.zsk` olayları, `muzzle`/`eject` ataşmanları, ≤1.200 üçgen, ≤24 kemik, 256×256 doku, ekran yerleşimi
   (eski MDL kare 0 ile kutu farkı NOTLAR'da), `iqm_check.py` PASS (`out/dogrulama.txt`).
8. `NOTLAR.md` güncel; tek komutla yeniden üretim.

## Kapsam
- Dokunma: çalışma klasörü dışı; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların varlıkları yok; Half-Life/Valve kodu yok. Temel Emre'nin `v_shot.blend`'i.
