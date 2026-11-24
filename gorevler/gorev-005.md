---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/src/ciktilar/gorev-001/tur-1/build_axe.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-001/tur-1/verify_export.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-001/tur-1/render_part.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-001/tur-1/build.ps1; C:/Quake Zero/zero_engine/src/ciktilar/gorev-001/tur-1/NOTLAR.md; C:/Quake Zero/zero_engine/src/ciktilar/gorev-001/tur-1/build; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/geometry_audit.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/previews.py; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero_engine/src/tools/iqm/inceleme; C:/Quake Zero/zero_engine/team/ZSKEL_SPEC.md; C:/Quake Zero/zero/progs/v_axe.blend; C:/Quake Zero/zero/progs/v_axe.mdl; C:/Quake Zero/zero/progs/ravens_fury_axe_texture.png; C:/Q zero notes/Quake Zero Notes/Raven's Fury Axe.md; C:/Quake Zero/zero_engine/src/sdk/example_lua/scripts/server/weapons_axe.lua
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X2b: balta düzeltmeleri

(gorev-004 aynı metindi; 26 Ekim gece Emre ertelemek isteyince yarıda durduruldu ve atölyede "işçide" aşamasında takılı kaldı. Bu görev onun yerine geçer.)

## Bağlam
gorev-001'de senin ürettiğin `v_axe.iqm` (14 kemik, 1.388 üçgen) teknik olarak doğru, ama aynı hattan gelen
tabancada Emre oyunda sorunlar gördü; tabanca gorev-003'te düzeltildi. Aynı düzeltmeleri baltaya uygula.
Senin balta hattın: `baglam/build_axe.py`, `verify_export.py`, `render_part.py`, `build.ps1`, `NOTLAR.md`,
`build/`. Tabanca düzeltmesinden yararlanabileceklerin: `baglam/geometry_audit.py` (eş düzlemli yüzey
denetimi) ve `baglam/previews.py`. (`baglam/NOTLAR.md` senin balta notun.) IQM'yi motor gibi çizmek için `baglam/inceleme/` (`iqm2obj.py`, `render_culled.py`).
Teslim yine `out/models/v_axe.iqm/.png/.zsk`. Blender kuralları aynı (`-b --factory-startup`, TEMP/TMP
klasör içinde, küçük resim kapalı, günlükler UTF-8).

## Kabul kriterleri
1. `idle`: döngü 2–3 s; en büyük kayma 0,25–0,6 birim ve dönme 0,8–2° (şu an 0,035 birim, görünmüyor);
   ilk ve son poz farkı < 0,01. Döngüde dikiş karesi tekrarı olmasın (son kare ilk kareyle aynıysa çıkar).
2. **IQM'den görsel kontrol:** `baglam/inceleme/` araçlarıyla, arka yüzler atılarak, teslim IQM'sinden
   `idle`, `swing1` temas, `swing2` temas karelerini ve göz-yakın balta başı görünüşünü çiz; kaynak .blend
   ile yan yana `out/preview/iqm_*.png`. Eksik ya da içi görünen yüz yok.
3. Eş düzlemli üst üste binen yüzey çiftlerini say (`geometry_audit.py` yöntemi) ve gider; önce/sonra sayısı
   NOTLAR'da. Görünüş modeli motorda düşük derinlik hassasiyetiyle çizilir; tabancada 55 çift vardı ve
   oyunda "kırık sürgü" görüntüsünün en olası sebebiydi.
4. El–balta kesişimi 0 (IQM geri okunarak). **Eli bütün olarak büyütme/genişletme yok** (tabancada yapılıp
   elin kalın görünmesine yol açtı); gerekiyorsa tek tek parmak/başparmak pozu. Elde ölçek değişikliği
   varsa NOTLAR'da sayıyla.
5. Değişmeyenler: sekans adları ve süreleri (`draw` 0,30 · `swing1`/`swing2` 0,50, temas ~0,20 s ·
   `holster` 0,25), `.zsk` olayları, `blade` ataşmanı, ≤1.500 üçgen, ≤24 kemik, 256×256 doku; balta sapı,
   ağız, X bantları, topuz ölçüleri; ekran yerleşimi (eski MDL kare 0 ile kutu farkı NOTLAR'da, IQM'den
   ölçülmüş); `iqm_check.py` PASS (`out/dogrulama.txt`).
6. `NOTLAR.md` güncel; tek komutla yeniden üretim. Ara dosyaları (`__pycache__`, `out/*.obj`) teslimde bırakma.

## Kapsam
- Dokunma: çalışma klasörü dışı; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların varlıkları yok; Half-Life/Valve kodu yok. Temel Emre'nin `v_axe.blend`'i.
