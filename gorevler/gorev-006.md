---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/build_pistol.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/verify_export.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/build.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/build.ps1; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/geometry_audit.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/previews.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/NOTLAR.md; C:/Quake Zero/zero_engine/src/ciktilar/gorev-003/tur-1/build; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero_engine/src/tools/iqm/inceleme; C:/Quake Zero/zero_engine/team/ZSKEL_SPEC.md; C:/Quake Zero/zero/progs/v_shot.blend; C:/Quake Zero/zero/progs/v_shot.mdl; C:/Quake Zero/zero/progs/v_shot_texture.png; C:/Q zero notes/Quake Zero Notes/Tactical Pistol (.45 ACP).md; C:/Quake Zero/zero_engine/src/sdk/example_lua/scripts/server/weapons_pistol.lua
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X1c: tabanca — ikinci el ve doğal başparmak

## Bağlam
Senin gorev-003 hattın (`baglam/build_pistol.py`, `verify_export.py`, `build.py`, `build.ps1`,
`geometry_audit.py`, `previews.py`, `NOTLAR.md`, `build/`) incelemeden geçti. Emre oyunda denedi:
"başparmak yukarı yamuk, el berbat görünüyor, **2. el de eklenmeli**".

Not: oyundaki "içli dışlı" görüntünün sebebi bulundu ve motorda düzeltildi (motor üçgen sırasını ters
yorumluyordu). **Dışa aktarıcının üçgen sırasını değiştirme**; motor artık normallere bakıp kendisi karar veriyor.

## İstenen
1. **Destek eli (sol el):** sağ elin aynalanmış/uyarlanmış kopyası, aynı ten ve doku, ayrı kemikler
   (ör. `l_wrist`, gerekirse parmaklar). `idle` ve `fire`'da iki elle tutuş (sol el kabzayı alttan/önden
   sarar, sol başparmak sağ başparmağın yanında). Ekranın sol altından gelen sol önkol görünür.
2. **Şarjör değişimi iki elle:** `reload`'da sol el boş şarjörü çıkarır (ya da düşer), yenisini alıp yerine
   takar. Şarjör sol eli takip eder (aynı kemiğe bağlanabilir ya da `magazine` kemiği sol ele göre canlandırılır).
3. **Doğal başparmak:** sağ başparmak keskin kırılma olmadan, kabzanın sol yanında/üstünde doğal açıyla.
   Eklem halkalarını tek tek yükseltip kırma yok; boğum boğum doğal bükülme.
4. **El görünümü:** elin bütününe ölçek/genişletme yok (gorev-003'te X %15, Y %70 genişletme vardı, el kalın
   görünüyordu). Kesişimi parmak pozuyla çöz. Gerekirse kaynak `v_shot.blend`'deki el geometrisine dön.

## Kabul kriterleri
1. Teslim `out/models/v_pistol.iqm/.png/.zsk`; `iqm_check.py` PASS (`out/dogrulama.txt`, UTF-8).
2. Sol el ve önkol `idle`, `fire`, `reload` göz görüntülerinde (90° FOV, orijin) görünür; `reload` orta
   karesinde sol el şarjörü tutar ve şarjör görüş alanında.
3. El–el ve el–silah kesişimi 0 (IQM geri okunarak, tüm sekans ve ara pozlarda); tablo NOTLAR'da.
4. Sağ elde bütün-el ölçek faktörü (1,1,1); sol el sağ elle aynı boyutta. Sayılar NOTLAR'da.
5. Başparmak: bitişik boğum segmentleri arası açı ≤ 35°; yan ve göz görüntüsünde doğal.
6. Değişmeyenler: sekans adları ve süreleri (`draw` 0,35 · `idle` döngü 2–3 s · `fire` 0,25 · `reload` 1,6 ·
   `holster` 0,25); `.zsk` olayları (şarjör çıkar/girer seslerinin karesi yeni animasyona göre güncellenebilir);
   `muzzle`/`eject` ataşmanları; `idle` salınımı 0,25–0,6 birim, `fire` tepe ≥4°/≥0,7 birim, sürgü ≥1,2;
   kabza kaynak ölçüsünde; eş düzlemli örtüşme 0; ≤ 24 kemik; doku 256×256. Üçgen bütçesi ikinci el
   için **≤ 1.600**.
7. IQM'den arka yüz atmalı görsel kontrol (`baglam/inceleme/`): `idle`, `fire` tepe, `reload` orta göz
   görüntüleri ve başparmak yakın planı, `out/preview/iqm_*.png`.
8. `NOTLAR.md` güncel; tek komutla yeniden üretim; ara dosya (`__pycache__`, `out/*.obj`, `build/tmp/*.png`) yok.

## Kapsam
- Dokunma: çalışma klasörü dışı; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların varlıkları yok; Half-Life/Valve kodu yok. Temel Emre'nin `v_shot.blend`'i.
