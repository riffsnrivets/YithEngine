---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/team/isaretli; C:/Quake Zero/zero_engine/src/ciktilar/gorev-007/tur-1-iptal-1; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/build_pistol.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/verify_export.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/build.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/build.ps1; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/NOTLAR.md; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/build; C:/Quake Zero/zero_engine/src/ciktilar/gorev-006/tur-1/out/v_pistol.blend; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero_engine/src/tools/iqm/inceleme; C:/Quake Zero/zero_engine/team/ZSKEL_SPEC.md; C:/Quake Zero/zero/progs/v_shot.blend; C:/Quake Zero/zero/progs/v_shot_texture.png; C:/Q zero notes/Quake Zero Notes/Tactical Pistol (.45 ACP).md; C:/Quake Zero/zero_engine/src/sdk/example_lua/scripts/server/weapons_pistol.lua
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X1d: tabanca elleri — kavrayan parmaklar, yuvarlak avuç, doğru sol kol

## Bağlam
Senin iki elli tabanca hattın (gorev-006: `baglam/build_pistol.py`, `verify_export.py`, `build.py`,
`build.ps1`, `NOTLAR.md`, `build/`, sahne `baglam/v_pistol.blend`) incelemeden geçti, ama Emre oyunda:
**"eller çok gevşek ve el ayasında problem var"**. Yönetici (Claude) teslim IQM'sini motor gibi pozlayıp
arka yüzleri atarak çizdi ve sorunları **kırmızı numaralı halkalarla** işaretledi:

- `baglam/isaretli/TABANCA_EL_SORUNLARI.md` — her numaranın sorunu ve olması gereken (önce bunu oku).
- `baglam/isaretli/tabanca_*.png` (tek elli sürüm, 1–8) ve `iki_el_*.png` (iki elli sürüm, 1–5).

Asıl sorun elin **yapısı**: parmaklar düz, paralel tüpler ve kabzayı sarmıyor; avuç ve el sırtı büyük düz
yüzlü bir blok; sol önkol ekranı boydan boya geçen yatay bir bant. Poz düzeltmesi yetmez, gerekirse el ve
parmak geometrisini yeniden kur. Başlamadan önce `baglam/v_shot.blend`'deki ve `baglam/v_pistol.blend`'deki
eli Blender'da incele, `baglam/inceleme/el_gorunumleri.py` ile aynı açılardan görüntü al ve işaretli
görüntülerle karşılaştır.

## Önceki deneme (26 Ekim, yarıda kaldı)
İlk denemen ChatGPT kotası dolunca yarıda kesildi (tur sayılmadı). Çalışman `baglam/tur-1-iptal-1/` altında:
`build_pistol.py`, `hand_geometry.py`, `acceptance_audit.py`, `report.py`, `NOTLAR.md`, `OZET.md`, `out/kabul.json`.
Oradan devam et. Kendi denetimine göre karşılanmayanlar: MCP/PIP/DIP açıları, parmak temasları, komşu üçgen
açısı ≤ 45°, sol el boyutu, avuç–kabza teması, reload'da sol el kavrayışı, sol önkol silueti.
Yöneticinin aday üzerindeki gözlemi (arka yüz atmalı IQM çizimi): sol el parmakları artık kıvrılıyor (iyi);
sağ el parmakları hâlâ büyük ölçüde düz; avuç hâlâ büyük köşeli blok; sol önkol kalın, köşeli, dirsekten
bükülmüş bir kol olarak ekrana giriyor (önceki yatay banttan da kötü). Son çalıştırmanda `out/preview/`
silinip yeniden üretilemedi; önce/sonra görüntülerini yeniden üret.

## Kabul kriterleri
1. **Kavrayan parmaklar (iki el):** kabzayı tutan her parmakta üç boğum bükülmesi: MCP 55–85°, PIP 75–105°,
   DIP 25–55°. Sağ orta/yüzük/serçe parmakların iç yüzeyi kabzaya değer (yüzey arası boşluk ≤ 0,08 birim,
   kesişim 0); parmak uçları kabzanın sol tarafında. Sol el parmakları sağ elin parmaklarının üstüne kıvrılıp
   onlara değer (≤ 0,08, kesişim 0). Açılar ve boşluklar NOTLAR'da parmak parmak tablo.
2. **Yuvarlak el:** avuç ve el sırtı en az 10 kenarlı kesitlerle, yumuşak; elin yüzeyinde (tırnaklar hariç)
   komşu üçgenler arası en büyük açı ≤ 45°. Avuç kabzanın arka yüzüne yaslanır (boşluk ≤ 0,1). Bütün-el ölçeği
   (1,1,1); el ölçüleri kaynak `v_shot.blend`'deki ele ±%10.
3. **Başparmaklar:** sağ başparmak gövdenin sol yanında, sürgünün altında ileri uzanır, yukarı kalkmaz; sol
   başparmak onun altında ileri. Bitişik segment açısı ≤ 35°.
4. **Sol kol:** göz kamerasında (90° FOV, orijin) sol önkol ekranın sol alt çeyreğinden girer; ekran yatayına
   göre 25–55° yukarı açıyla silaha gider; görünen önkol uzunluğu ekran genişliğinin ≤ %40'ı. Ölçüm NOTLAR'da.
5. **İşaretlere yanıt:** `out/preview/once_sonra_*.png`: `baglam/isaretli/` içindeki her görüntünün açısından
   yeni modelin görüntüsü yan yana (`el_gorunumleri.py` ile, teslim IQM'sinden, arka yüzler atılarak).
   `NOTLAR.md`'de "İşaret no → ne yapıldı" tablosu (tek elli 1–8, iki elli 1–5).
6. Değişmeyenler: sekans adları ve süreleri (`draw` 0,35 · `idle` döngü 2–3 s · `fire` 0,25 · `reload` 1,6 ·
   `holster` 0,25); `.zsk` olayları; `muzzle`/`eject`; `reload`'da sol el şarjörü değiştirir ve şarjör görüş
   alanında; `idle` salınımı 0,25–0,6 birim; `fire` tepe ≥4°/≥0,7 birim, sürgü ≥1,2; kabza kaynak ölçüsünde;
   eş düzlemli örtüşme 0; tüm sekans ve ara pozlarda el–el ve el–silah kesişimi 0; ≤ 24 kemik; doku 256×256;
   üçgen ≤ 2.000; `iqm_check.py` PASS (`out/dogrulama.txt`, UTF-8). Dışa aktarıcının üçgen sırasını değiştirme.
7. `NOTLAR.md` güncel; tek komutla yeniden üretim; ara dosya (`__pycache__`, `out/*.obj`, `build/tmp/*.png`) yok.

## Kapsam
- Dokunma: çalışma klasörü dışı; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların varlıkları yok; Half-Life/Valve kodu yok. Temel Emre'nin `v_shot.blend`'i.
