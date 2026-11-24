---
isci: codex
is_turu: blender
tur_siniri: 2
baz: 
derleme: hayir
model: gpt-6.1-sol
efor: high
sure_dk: 30
baglam: ciktilar/gorev-009/tur-3
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X1f: sağ avuç geometrisi (16 kenar, sık halka) ve avuç dokusu

## Bağlam
gorev-009 tur 3'te parmaklar, boşluklar, kesişim ve sol el geçti; **kalan tek sorun sağ avucun düz panelli
görünmesi.** Sebep ölçüldü: geometri değişmedi, yalnız normaller yumuşatıldı. Bu görev yalnız sağ avucun
geometrisini (ve avuçta bozulan rengi) düzeltir. Ne yapılacağı aşağıda satır satır yazıyor; yeni yöntem arama,
tarife uy.

**İlk adım (zorunlu):** `baglam/tur-3/` içeriğini çalışma klasörünün köküne kopyala (`istem.txt`, `isci.log`,
`isci_son_mesaj.txt`, `OZET.md`, `OZET_onceki_tur.md` hariç). İçindeki `baglam/` klasörü köke birleşir; betiklerin
`baglam/...` yolları böylece çalışır. Sonra `python -B build.py` bir kez çalışsın ve tur 3 sonucunu yeniden
ürettiğini gör (aynı ölçümler). Tur 3 incelemesinin bulguları aşağıdaki adımlara işlendi.

**Süre:** 30 dk. Önce 1–3. adımları yap, üret, `OZET.md`'yi erken yaz; sonra 4–5.

## Yapılacaklar (`hand_geometry.py`, yalnız `right_palm`)
1. **Kenar sayısı 16:** satır 16 `if palm:sides=10` → `if palm:sides=16`. Satır 35
   `normals=list(range(0,361,36))` → `normals=[k2*360/sides for k2 in range(sides+1)]`.
2. **Sık halka:** satır 69–71'deki sağ `cs`/`rr`/`ee` listesini, x=10.3'ten x=14.65'e kadar halka aralığı
   **≤ 0,45 birim** olacak şekilde yeniden örnekle: mevcut 7 avuç noktasından (x=10.3…14.65) Catmull-Rom ile
   merkez, `rr` ve `ee` değerlerini ara halkalar için enterpole et (ilk nokta x=-10.2 önkol olarak aynen kalır).
   Bilekten avuca geçiş için x=7.5 ve x=9.2'de iki ara halka ekle; değerleri önkol (1.0 / 1.3) ile x=10.3 halkası
   (.45 / .75) arasında **smoothstep** ile ver (alt görünümdeki boğum gitsin).
3. **Uç kapağı:** satır 48–51'de avuç için sivri `pole` (`+Vector((.18,0,0))`) yerine: son halkadan sonra
   `rr`/`ee` değerleri %60 ve %25'e küçülen iki halka (x +0.12 ve +0.20), sonra merkezde düz bir kutup
   (son halkadan +0.04). Sivri yelpaze üçgeni kalmasın.
4. **Avuç rengi:** tur 3 önizlemesinde sağ avuç gri/siyah, parmaklar kahverengi. Önce sebebi ölç:
   (a) avuç köşelerinin UV'leri parmaklarınkiyle aynı doku bölgesinde mi (`(.82..85, .55..58)`),
   (b) normal gevşetme döngüsü (satır 126–140) avuçta normalleri içe mi çeviriyor (köşe normali · dışa doğru
   yüz normali < 0.2 olan köşe sayısı). Hangisiyse onu düzelt; normaller için yeni 16 kenarlı geometride döngü
   gerekmiyorsa avuçta **yalnız düz ortalama** (komşu yüz normallerinin alan ağırlıklı ortalaması) kullan.
   NOTLAR'a ölçümü ve kararı yaz.
5. Kesişim çıkarsa (avuç arka kabzaya girerse) yalnız kabza tarafındaki 3 köşe sırasını içeri çek; arka kabza temas
   şeridini (boşluk ≤ 0,1) koru. Avuç içi şişkinliği ekleme (tur 3'te 8 kesişim verdi).

## Kabul kriterleri
1. **Sağ avuç yuvarlak:** avuç kesitleri 16 kenarlı; x=10.3–14.65 arası halka aralığı ≤ 0,45; sağ **avuç** yüzeyinde
   komşu üçgen açısı ≤ 30° (yönetici düzeltmesi, tur 1 sonrası: parmaklar kapsam dışı olduğundan ölçüt avuçla sınırlı); `once_sonra_sag_el_avuc_ici/el_sirti/alt.png` görüntülerinde **sonra** tarafında
   geniş düz panel ve sivri uç yok, alt görünümde önkol–avuç geçişinde boğum yok.
2. **Avuç rengi:** sonra görüntülerinde sağ avuç parmaklarla aynı tonda (avuç ve parmak bölgelerinin ortalama
   parlaklık farkı ≤ %15; `out/renk_olcum.json`'a yaz).
3. Tur 3'te geçenler korunur: avuç–arka kabza boşluğu ≤ 0,1, orta/yüzük/serçe ≤ 0,08, kesişim 0 (tüm sekanslar,
   çeyrek kare); MCP/PIP/DIP aralıkta; işaret tetikte; başparmak ≤ 35°; bütün-el ölçeği (1,1,1); ölçüler ±%10.
4. Sol el/kol değişmez (bind pozunda ≤ 0,001, `baglam/tur-1-iptal-2` IQM'sine göre).
5. Değişmeyenler: sekans adları/süreleri, `.zsk` olayları ve baytları, ataşmanlar, kabza, ≤ 24 kemik, 256×256
   doku, **≤ 2.400 üçgen** (bu görev için yükseltildi), eş düzlemli örtüşme 0, `iqm_check.py` PASS
   (`out/dogrulama.txt`).
6. `out/preview/once_sonra_sag_el_*.png` dört açı; **öncesi = tur 3** (`baglam/tur-3/out`), sonrası = bu tur.
   `build.py` satır 18'deki `once` yolunu buna göre değiştir.
7. `NOTLAR.md` başlığı "X1f"; ölçüm tablosu; 1–5. adımlar için "ne yapıldı"; avuç rengi teşhisi; tek komut;
   ara dosya yok. `OZET.md` NOTLAR ile tutarlı.

## Kapsam
- Dokunma: çalışma klasörü dışı; sol el ve sol kol; parmak ve başparmak geometrisi; `baglam/inceleme/` betikleri
  (kopyası dahil); motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların varlıkları yok; Half-Life/Valve kodu yok.
