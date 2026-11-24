# gorev-009 tur 1 incelemesi (claude)
Karar: DUZELT

Genel durum: teslim yarım. `OZET.md` kendisi "Çalışma sürüyor ... Henüz kabul sağlandığı iddia edilmez" diyor.
Üretim, Blender betiğinin son adımında `task_audit.py` sözdizimi hatasıyla çökmüş (`out/uretim.log` sonu:
`task_audit.py, line 34 ... SyntaxError: '[' was never closed`). `NOTLAR.md`, `out/dogrulama.txt` ve
`out/preview/*.png` yok; `out/preview/` boş.

| # | Kriter | Sonuç (GEÇTİ/KALDI) | Kanıt (dosya:satır ya da URL) |
|---|--------|---------------------|-------------------------------|
| 1 | Sağ avuç/el sırtı yuvarlak (komşu üçgen açısı ≤ 45°, kesit ≥ 10 kenar) | KALDI | `out/acceptance_geometry.json`: `max_adjacent_triangle_angle = 55.74` (> 45°). Kesit kenar sayısı ölçülmemiş; `once_sonra` görüntüsü yok. |
| 2 | Avuç–kabza boşluğu ≤ 0,1, kesişim 0 | KALDI (kanıt eksik) | `palm_weapon_gap_upper_bound = 0.0928` sağlıyor, bind pozu kesişimi `uretim.log`'da 0. Ama NOTLAR'da ölçüm yok ve çöken bir üretimden gelen ara sonuç bu. Tek başına geçerli sayılmaz. |
| 3 | Sağ parmaklar: boşluk ≤ 0,08; MCP/PIP/DIP aralıkta; işaret tetikte; başparmak ≤ 35° | KALDI (kanıt eksik) | Orta/yüzük/serçe: 70/89/41°, boşluk 0.042/0.054/0.067. Başparmak 3,7–7,6° (`uretim.log` IQM READBACK). İşaret parmağının tetikte olduğu gösterilmemiş (`right_index` açıları 5.7/40.3/76.5, `angles_pass:false`; tetik parmağı için bekleniyor olabilir ama görüntü ya da not yok). NOTLAR'da yazılmamış. |
| 4 | Bütün-el ölçeği (1,1,1); ölçüler kaynağa ±%10 | KALDI (kanıt eksik) | `right_whole_hand_scale [1,1,1]`, `dimension_ratio [0.990, 1.088, 0.952]` aralıkta, ama NOTLAR'da yok ve üretim tamamlanmamış. |
| 5 | Sol el/kol bind pozunda değişmez (≤ 0,001), ölçüm NOTLAR'da | KALDI | Bu karşılaştırmayı yapan `task_audit.py:34` sözdizimi hatası yüzünden hiç çalışmamış. NOTLAR.md yok. |
| 6 | Değişmeyenler, `iqm_check.py` PASS, `out/dogrulama.txt` | KALDI | `out/dogrulama.txt` yok. `iqm_check.py` hiç çalıştırılmamış. Çarpışma/eş düzlemli ölçümler `uretim.log`'da 0, 5 kemik, 2000 üçgen; ama dokunun 256×256 olduğu, sekansların/olayların değişmediği gibi karşılaştırmalar çöken denetimin içindeydi. |
| 7 | `out/preview/once_sonra_sag_el_*.png` (4 açı, öncesi/sonrası) | KALDI | `out/preview/` boş. |
| 8 | NOTLAR.md (ölçüm tablosu, işaret no → yapılan, tek komut); ara dosya yok | KALDI | `NOTLAR.md` yok. `__pycache__/` var (4 adet .pyc). `diagnose_right.py` gibi teşhis betikleri teslimde duruyor. |

## Başarısız kriterler için düzeltme
1. **`task_audit.py:34`, `anim_bytes()`:** satır sonuna kapanan `]` eksik. Satır şöyle olmalı:
   `return [d[h[16]:h[16]+88*h[15]], d[h[18]:h[18]+20*h[17]], d[h[21]:h[21]+2*h[19]*h[20]]]`.
   Sonra `build.py`'yi baştan çalıştır ve `out/uretim.log`'un hatasız bittiğini doğrula.
2. **Kriter 1, `hand_geometry.py` (sağ avuç/el sırtı halkaları):** komşu üçgen açısı 55,7°. Önce bu açının hangi
   kenarda olduğunu (`acceptance_audit.py` içindeki açı ölçümü) üçgen ya da halka indeksiyle raporla. Avuç/el sırtı
   kesitlerini en az 10 (tercihen 12) kenarlı yap ya da köşe halkasını yumuşat; 45° altına in. Tırnaklar hariç sağ
   el yüzeyi için en büyük açıyı ve kesit kenar sayısını ayrı ayrı ölç ve raporla. Üçgen bütçesi (≤ 2000) şu an tam
   dolu: ek kenarları sağ elin başka yerinden geri kazan, sol ele dokunma.
3. **Kriter 3:** işaret parmağının tetikte olduğunu ölçümle göster (parmak ucu/iç yüz ile tetik arası mesafe) ve
   `angles_pass:false` neden kabul edilebilir, NOTLAR'da açıkla.
4. **Kriter 5:** düzeltilmiş `task_audit.py` sol el/kol köşe hatasını `baglam/tur-1-iptal-2/out/models/v_pistol.iqm`
   ile karşılaştırsın. Sayıyı NOTLAR'a yaz.
5. **Kriter 6:** `iqm_check.py`'yi teslim IQM'si üzerinde çalıştır ve çıktıyı UTF-8 olarak `out/dogrulama.txt`'ye
   yaz. Sekans adları/süreleri, `.zsk` olayları, ataşmanlar, doku 256×256, sürgü/kabza ölçüleri ve üçgen sırası
   karşılaştırmalarını da buraya ekle.
6. **Kriter 7:** `baglam/inceleme/el_gorunumleri.py` ile, arka yüzler atılarak, `avuc_ici`, `el_sirti`, `alt`,
   `goz` açılarını üret. Her birinde öncesi (`tur-1-iptal-2`) ve sonrası yan yana olsun. Dosya adı:
   `out/preview/once_sonra_sag_el_<aci>.png`.
7. **Kriter 8:** `NOTLAR.md` yaz: kriter 1–6 ölçüm tablosu, işaret no → ne yapıldı (tek elli 2, 4, 6, 8; iki elli
   3, 4), tek komutla üretim satırı. `__pycache__/`, `out/*.obj` ve `build/tmp/*.png` dosyalarını sil.
   `OZET.md`'yi gerçek durumla güncelle.

## Notlar
- Sınırlı süre içinde (30 dk) kısmi ölçümler olumlu: avuç boşluğu 0,093, orta/yüzük/serçe açıları ve boşlukları
  aralıkta, başparmak ≤ 8°, tüm sekanslarda el–silah ve el–el kesişimi 0, eş düzlemli örtüşme 0, 5 kemik,
  2000 üçgen. Asıl eksik: avuç yuvarlaklığı ve kanıt/teslim dosyaları.
- `acceptance_geometry.json`'da sol serçe parmak boşluğu `0.273` (`gap_pass:false`). Sol ele dokunulmaması
  gerektiği için bu muhtemelen önceki durumdan geliyor; kriter 5 ölçümüyle doğrulanmalı.
- `out/` altındaki JSON'larda yollar `gorev-009/tur-1` klasörünü gösteriyor (beklenen; çıktı oradan kopyalanmış).
- Çalışma kaydı (araclar.log / izin.log) teslimde yok. İşçi bir şey çalıştırdığını iddia etmediği için
  karşılaştırılacak iddia da yok.
