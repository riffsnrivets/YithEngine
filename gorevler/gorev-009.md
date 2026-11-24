---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/src/ciktilar/gorev-007/tur-1-iptal-2; C:/Quake Zero/zero_engine/team/isaretli; C:/Quake Zero/zero_engine/src/tools/iqm/inceleme; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero/progs/v_shot.blend
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X1e: tabanca sağ el — yuvarlak avuç ve kabzaya oturan parmaklar

## Bağlam
Tabanca ellerini yeniden kurma işi (gorev-007) bir tura sığmadı; iki kez yarıda kaldı (kota, 30 dk sınırı).
İş parçalara bölündü. **Bu görev yalnızca sağ el.** Sol el ve sol kol sonraki görev; onlara dokunma.

Senin son çalışman `baglam/tur-1-iptal-2/` altında (`build_pistol.py`, `hand_geometry.py`, `fit_contacts.py`,
`fit_little.py`, `acceptance_audit.py`, `build.py`, `verify_export.py`, `out/models/v_pistol.iqm` ...).
Oradan devam et: sağ parmaklar artık kabzanın etrafında kıvrılıyor (iyi), ama **sağ avuç ve el sırtı hâlâ büyük
düz yüzlü bir blok**. Sorun açıklamaları ve kırmızı işaretli görüntüler: `baglam/isaretli/TABANCA_EL_SORUNLARI.md`
(tek elli 2, 4, 6, 8 ve iki elli 3, 4 numaralar bu görevi ilgilendirir).

**Süre:** tur 30 dakikayla sınırlı. Önce çalışan bir teslim üret ve `OZET.md`'yi erken yaz; kalan sürede iyileştir
ve özeti güncelle. Uzun deneme döngülerinden kaçın.

## Kabul kriterleri
1. **Sağ avuç ve el sırtı yuvarlak:** sağ el yüzeyinde (tırnaklar hariç) komşu üçgenler arası en büyük açı ≤ 45°;
   avuç/el sırtı kesitleri en az 10 kenarlı. Büyük düz yüzey yok (`once_sonra` görüntülerinde görünür).
2. **Avuç kabzaya oturur:** sağ avuç iç yüzü ile kabzanın arka yüzü arası boşluk ≤ 0,1 birim, kesişim 0.
3. **Sağ parmaklar:** orta/yüzük/serçe iç yüzleri kabzaya ≤ 0,08 birim, kesişim 0; MCP 55–85°, PIP 75–105°,
   DIP 25–55°. İşaret parmağı tetikte. Sağ başparmak ileri, yukarı kalkmaz (segment açısı ≤ 35°).
4. Bütün-el ölçeği (1,1,1); sağ el ölçüleri kaynak `baglam/v_shot.blend`'deki ele ±%10.
5. **Sol el ve sol kol değişmez:** bind pozunda sol el/kol köşeleri `baglam/tur-1-iptal-2/out/models/v_pistol.iqm`
   ile aynı (≤ 0,001 birim). Ölçüm NOTLAR'da.
6. Değişmeyenler: sekans adları/süreleri, `.zsk` olayları, ataşmanlar, `idle`/`fire`/sürgü ölçüleri, kabza ölçüsü,
   eş düzlemli örtüşme 0, tüm sekans ve ara pozlarda el–silah ve el–el kesişimi 0, ≤ 24 kemik, 256×256 doku,
   ≤ 2.000 üçgen, `iqm_check.py` PASS (`out/dogrulama.txt`, UTF-8). Dışa aktarıcının üçgen sırası değişmez.
7. `out/preview/once_sonra_sag_el_*.png`: `baglam/inceleme/el_gorunumleri.py` ile, teslim IQM'sinden, arka yüzler
   atılarak; `avuc_ici`, `el_sirti`, `alt`, `goz` açıları, öncesi (`tur-1-iptal-2`) ve sonrası yan yana.
8. `NOTLAR.md`: ölçüm tablosu; "işaret no → ne yapıldı" (tek elli 2, 4, 6, 8; iki elli 3, 4); tek komutla üretim;
   ara dosya (`__pycache__`, `out/*.obj`, `build/tmp/*.png`) yok.

## Kapsam
- Dokunma: çalışma klasörü dışı; sol el ve sol kol; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların varlıkları yok; Half-Life/Valve kodu yok.
