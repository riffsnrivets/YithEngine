# gorev-009 tur 3 incelemesi (claude)
Karar: DUZELT

Genel durum: Bu turda sağ elin geometrisi değişmedi. Avuç hâlâ 10 kenarlı (`hand_geometry.py:16` `if palm:sides=10`, `:35` 36° adım). Yapılan iş köşe normallerini ortalamak ve önizleme ile teslim temizliği. İşçi bunu kendisi de söylüyor: `OZET.md` "genel kabul FAIL", `out/kabul.json` `"accepted": false`. Önceki turdan kalan kriter 8 (ara dosyalar) düzeldi. Kriter 1'in görsel koşulu yine sağlanmıyor.

| # | Kriter | Sonuç (GEÇTİ/KALDI) | Kanıt (dosya:satır ya da URL) |
|---|--------|---------------------|-------------------------------|
| 1 | Sağ avuç/el sırtı yuvarlak: komşu üçgen açısı ≤ 45°, kesit ≥ 10 kenar, `once_sonra` görüntülerinde büyük düz yüzey yok | KALDI | Sayılar sınırda geçiyor: `out/task_audit.json` `max_right_adjacent_triangle_angle = 44.66`, `palm_section_sides = 10`. **Görsel koşul yine sağlanmıyor.** `out/preview/once_sonra_sag_el_avuc_ici.png` dosyasında sonra (sağ) ile önce (sol) neredeyse aynı: avuç, karenin çoğunu kaplayan ve dikişleri görünen 3–4 geniş düz panel. `once_sonra_sag_el_alt.png` dosyasında sonradaki sağ avuç alttan bakınca köşeli, altıgen gibi bir blok; önkola geçişte boğum var. Öncesindeki yuvarlak tüpten daha kötü görünüyor. `el_sirti.png` dosyasında normal yumuşatması gölgeyi biraz düzeltmiş, ama siluet hâlâ uzun düz panellerden oluşuyor ve avuç ucunda sivri parçalar duruyor. Sebep: geometri değişmedi. İşçinin kendi ölçümüne göre avuç kesitleri arası 1.106 birim (`palm_max_section_spacing`), önkol hariç en uzun kenar 2.068 (`right_hand_without_forearm_max_edge`). Bu yoğunluktaki bir ağ yuvarlak görünmez. |
| 2 | Avuç–kabza boşluğu ≤ 0,1, kesişim 0 | GEÇTİ | `out/task_audit.json` `right_palm_backstrap.sampled_gap_upper_bound = 0.0923`. Kesişim için `out/uretim.log` IQM READBACK'e baktım: tüm sekanslarda `max_triangle_pairs: 0`. |
| 3 | Orta/yüzük/serçe ≤ 0,08, kesişim 0; MCP/PIP/DIP aralıkta; işaret tetikte; başparmak ≤ 35° | GEÇTİ | Boşluklar 0.0415 / 0.0538 / 0.0655. Açılar 70.0/89.2/41.3° (`NOTLAR.md`, `out/acceptance_geometry.json`). İşaret–tetik arası 0.0189. Başparmak: tasarımda 2.4/5.2/8.2°, IQM readback'te ≤ 7.6° (`out/uretim.log`). |
| 4 | Bütün-el ölçeği (1,1,1); ölçüler kaynağa ±%10 | GEÇTİ | `out/uretim.log` `right_whole_hand_scale [1,1,1]`. Oranlar [0.990, 1.088, 0.952] (`NOTLAR.md` tablosu). |
| 5 | Sol el/kol bind pozunda değişmez (≤ 0,001), ölçüm NOTLAR'da | GEÇTİ | `out/task_audit.json`: `left_vertex_count 1665`, `left_bind_max_error 0.0`. Aynı sonuç `NOTLAR.md` tablosunda da var. |
| 6 | Değişmeyenler; `iqm_check.py` PASS; `out/dogrulama.txt` | GEÇTİ | `out/dogrulama.txt`: `RESULT: PASS (0 errors)`. Animasyon ve ZSK baytları birebir aynı (`animation_binary_identical`, `zsk_byte_identical`: true). 1994 üçgen, 5 kemik. Eş düzlemli örtüşme 0. Tüm sekanslarda çeyrek kare örneklemesiyle el–silah ve el–el kesişimi 0 (`out/uretim.log`). |
| 7 | `out/preview/once_sonra_sag_el_*.png`: 4 açı, öncesi/sonrası, `el_gorunumleri.py`, arka yüzler atılarak | GEÇTİ | Dört dosya da var. `build.py` iki IQM'yi `iqm2obj.py` ile OBJ'ye çevirip `el_gorunumleri.py` ile çiziyor, sonra `compose.py` ile birleştiriyor. `out/obj_sonra.log`: `0/1994 face windings aligned`, yani önizlemede hiçbir yüzün sarımı çevrilmemiş, ters yüz gizlenmiyor. |
| 8 | `NOTLAR.md`: ölçüm tablosu, işaret no → yapılan, tek komut; ara dosya yok | GEÇTİ | Tablo, işaret listesi ve tek komut (`./build.ps1` / `python -B build.py`) yerinde. `__pycache__`, `out/*.obj` ve `build/tmp/*.png` yok; `build.py` içindeki `finally` bloğu bunları temizliyor. Teşhis betikleri `build/teshis/` altına taşınmış. Önceki turdan kalan madde düzeldi. |

## Başarısız kriterler için düzeltme
1. **Kriter 1, `hand_geometry.py` `tube()` ve sağ avuç kurulumu (satır 12–16, 33–36, 58–73):** Normal yumuşatması yetmedi; geometri değişmeli.
   - `satır 16`: `if palm:sides=10` → `sides=16`.
   - `satır 35`: `normals=list(range(0,361,36))` → `360/sides` adımlı liste, örneğin `[i*360/sides for i in range(sides+1)]`. 36°'lik destek düzlemleri ~22,5°'ye iner.
   - `satır 58–72`: avuç halkalarını (`cs`/`rr`/`ee`) yaklaşık 0,5 birim aralıkla sıklaştır. Ara halkaları mevcut halkalar arasında doğrusal ya da Catmull-Rom enterpolasyonuyla üret. Hedef `palm_max_section_spacing ≲ 0,5`.
   - Alt görünümdeki altıgen siluet ve önkol boğumu için `ee` elips yarı eksenlerini avuç boyunca yumuşak değiştir. Bilek halkasından avuca geçişe en az iki ara halka koy.
   - Avuç ucundaki kutup kapağı (`satır 48–51`, `pole` + `Vector((.18,0,0))`) sivri yelpaze üçgenleri üretiyor. Kapağı bir ya da iki küçülen halkayla kapat.
   - **Üçgen bütçesi** 1994/2000: kenarları sağ önkoldan geri kazan. Önkol 20,6 birimlik tek segment, oradaki halkalar 6–8 kenara inebilir. Ya da orta/yüzük/serçe uç kapaklarının kenar sayısını azalt. Silahın üçgen sırası ve sol el değişmesin.
   - Sonra yeniden ölç: avuç boşluğu ≤ 0,1, kesişim 0, komşu açı ≤ 45°. `avuc_ici`, `el_sirti` ve `alt` görüntülerinde sonranın öncesinden **belirgin biçimde** daha yuvarlak göründüğünü gözle doğrula.
   - Kesişim çıkarsa (OZET: %10 iç-avuç şişkinliği 8 çift verdi), şişkinliği yalnızca avuç kenarlarına ver; arka kabza temas şeridini sabit tut.

## Notlar
- `NOTLAR.md` başlığı hâlâ "X1e — sağ el, tur 2" ve "Ölçülen koşullar: FAIL". `İşaret no` tablosunda "Tek elli 4: Avuç/el sırtı kesitleri … yuvarlatıldı" yazıyor, ama görüntüler bunu desteklemiyor.
- `out/kabul.json` içindeki `palm_section_spacing`, `surface_edge_length` ve `palm_added_bulge` ölçütleri `gorev.md`'de yok, büyük olasılıkla düzeltme geri bildiriminden geliyor. Bu incelemede yalnızca kriter 1'in görsel koşulunu açıklamak için kullandım.
- `el_sirti` ve `goz` görüntülerinde "sonra" tarafındaki sağ el kahverengi değil, gri/siyah ve mat görünüyor; parmaklar kahverengi kalmış. Doku ya da UV ataması avuçta bozulmuş olabilir (OZET: "eksik doku yolu düzeltildi"). Kontrol et.
- İşçi bağlam kopyasındaki `baglam/inceleme/el_gorunumleri.py` dosyasını değiştirmiş (bytecode kapatma). Çalışma klasörü içinde, zararsız, ama referans betiğe dokunulmamalı.
- Orta, yüzük ve serçe aynı yolu ve profili kullanıyor (açılar birebir aynı). Kriteri karşılıyor ama doğal görünmeyebilir.
- Araç kaydı (araclar.log / izin.log) teslimde yok. Çalıştırma iddialarını üretim loglarıyla karşılaştırdım (`out/uretim.log` sonu `DONE`, `dogrulama.txt` PASS, `obj_*.log`); tutarlılar.
