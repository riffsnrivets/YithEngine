# gorev-009 tur 2 incelemesi (claude)
Karar: DUZELT

Genel durum: tur 1'e göre büyük ilerleme var. Üretim baştan sona çalışıyor (`out/uretim.log` sonu `DONE`).
`iqm_check.py` PASS veriyor, `NOTLAR.md`, `out/kabul.json` ve dört `once_sonra` görüntüsü teslimde. Ölçülen
sayısal koşulların hepsi sağlanıyor. İki şey kaldı: (a) `avuc_ici` görüntüsünde sağ avuç, öncesindekiyle hemen hemen
aynı büyük düz yüzeyli levha olarak görünüyor. Kriter 1 bunu açıkça istiyor. (b) `__pycache__/` teslimde duruyor.

| # | Kriter | Sonuç (GEÇTİ/KALDI) | Kanıt (dosya:satır ya da URL) |
|---|--------|---------------------|-------------------------------|
| 1 | Sağ avuç/el sırtı yuvarlak: komşu üçgen açısı ≤ 45°, kesit ≥ 10 kenar, büyük düz yüzey yok (görüntüde) | KALDI | Sayısal ölçümler sağlanıyor: `out/task_audit.json` `max_right_adjacent_triangle_angle = 44.66`, `right_palm = 43.95`, `palm_section_sides = 10` (`hand_geometry.py:16,35`: 36°'lik destek düzlemli 10-gen). **Görsel koşul sağlanmıyor:** `out/preview/once_sonra_sag_el_avuc_ici.png` dosyasında sonra (sağ) ile önce (sol) neredeyse aynı. Avuç, karenin çoğunu kaplayan, 3–4 geniş düzlemden oluşan ve dikişleri görünen bir levha. `el_sirti` görüntüsünde parmak tarafı yuvarlanmış, ama el sırtı yine uzun düz paneller hâlinde. 10 kenarlı kesit 45° sınırını ancak karşılıyor, düz görünümü gidermiyor. |
| 2 | Avuç–kabza boşluğu ≤ 0,1, kesişim 0 | GEÇTİ | `out/task_audit.json` `right_palm_backstrap.sampled_gap_upper_bound = 0.0923`. Ölçüm yalnızca arka yüzlere bakan kabza üçgenlerine karşı yapılıyor (`task_audit.py:55-57`). Kesişim: `out/uretim.log` IQM READBACK'te tüm sekanslarda `max_triangle_pairs: 0`. |
| 3 | Orta/yüzük/serçe ≤ 0,08 ve kesişim 0; MCP/PIP/DIP aralıkta; işaret tetikte; başparmak ≤ 35° | GEÇTİ | Boşluklar 0.0415 / 0.0538 / 0.0655 (`out/task_audit.json`). Açılar 70.0/89.2/41.3° (`out/acceptance_geometry.json` `fingers.right_middle`, `angles_pass: true`). İşaret–tetik arası 0.0189 (`right_index_trigger`). Başparmak segmentleri: tasarımda 2.4/5.2/8.2°, IQM readback'te ≤ 7.6°. |
| 4 | Bütün-el ölçeği (1,1,1); ölçüler kaynağa ±%10 | GEÇTİ | `out/uretim.log` `right_whole_hand_scale [1,1,1]`. `dimension_ratio [0.990, 1.088, 0.952]` (`NOTLAR.md` tablosu). |
| 5 | Sol el/kol bind pozunda değişmez (≤ 0,001), ölçüm NOTLAR'da | GEÇTİ | `task_audit.py:25-30` iki IQM'nin `l_wrist` köşelerini sıralı çoklu küme olarak karşılaştırıyor. Sonuç 1665 köşe, en büyük fark 0.0 (`out/task_audit.json`, `NOTLAR.md`). |
| 6 | Değişmeyenler; `iqm_check.py` PASS; `out/dogrulama.txt` | GEÇTİ | `out/dogrulama.txt`: `RESULT: PASS (0 errors)`, 5 kemik, 1994 üçgen, 2 ataşman, 5 olay. Poz/anim/frame baytları birebir aynı, ZSK baytları birebir aynı (`task_audit.py:32-36`, `true/true`). Doku 256×256 (PNG başlığını okudum). Eş düzlemli örtüşme 0. Tüm sekanslarda çeyrek kare örneklemesiyle el–silah ve el–el kesişimi 0. Kendi karşılaştırmam: eski ve yeni IQM'de birebir aynı olan 1194 üçgen (silah ve sol el) aynı sırada duruyor. |
| 7 | `out/preview/once_sonra_sag_el_*.png`: 4 açı, öncesi/sonrası, `el_gorunumleri.py`, arka yüz atılarak | GEÇTİ | Dört dosya da var: `avuc_ici`, `el_sirti`, `alt`, `goz`. Solda önce, sağda sonra. `build.py:18-24` iki IQM'yi `iqm2obj.py` ile OBJ'ye çeviriyor, `el_gorunumleri.py` ile çiziyor, `compose.py` ile yan yana koyuyor. |
| 8 | `NOTLAR.md`: ölçüm tablosu, işaret no → yapılan, tek komut; ara dosya yok | KALDI | Tablo, işaret listesi ve tek komut (`./build.ps1` / `python -B build.py`) yerinde. Ama `__pycache__/` teslimde duruyor (5 `.pyc`). `acceptance_audit`, `hand_geometry` ve `task_audit` dosyalarının zamanı 13:43, yani son üretimde yeniden yazılmışlar. Sebep: Blender kendi Python'unda `PYTHONDONTWRITEBYTECODE` ortam değişkenini yok sayıyor. `build/diagnose_right.py` teşhis betiği de hâlâ teslimde. |

## Başarısız kriterler için düzeltme
1. **Kriter 1, `hand_geometry.py` `tube()` / sağ avuç (`satır 16, 34-36, 68-72`):**
   - Avuç kesitini 10'dan 14–16 kenara çıkar. `if palm:sides=10` satırını değiştir ve `normals=list(range(0,361,36))`
     adımını `360/sides` yap. Kesitler arası açı 36°'den ~24°'ye iner, geniş düzlemler daralır.
   - Avuç bölgesindeki halkaları (x = 10.3 … 14.65) sık ve eşit aralıklı tut. Gerekirse 10.3 ile 12.6 arasına bir halka
     daha ekle. Uzun tek parça paneller kırılsın.
   - Üçgen bütçesi (şu an 1994/2000) için kenarları sağ önkoldan geri kazan. `cs[0]=(-10.2,…)` ile `(10.3,…)` arası tek
     uzun segment görünmüyor, oradaki halkalar daha az kenarlı olabilir. Ya da işaret dışındaki parmaklarda uç kapağı
     kenarını azalt. Sol ele dokunma.
   - Sonra `once_sonra_sag_el_avuc_ici.png` ve `el_sirti.png` dosyalarında sonranın öncesinden belirgin biçimde daha
     yuvarlak göründüğünü kontrol et. Kriter 2'deki 0,1 avuç boşluğunu da yeniden ölç.
2. **Kriter 8, `build.py`:**
   - Blender çağrısına (`build.py:13`) `--python-use-system-env` ekle, ya da `build_pistol.py` başında
     `sys.dont_write_bytecode=True` yap.
   - Bu da yetmezse `finally` bloğundaki (`build.py:28-29`) temizlik listesine `__pycache__` dizinini silme adımı ekle
     (`shutil.rmtree(ROOT/'__pycache__',ignore_errors=True)`).
   - `build/diagnose_right.py` dosyasını sil.
   - `OZET.md` dosyasını gerçek son durumla güncelle. Şu an "Üretim zinciri çalıştırılıyor … genel kabul iddia edilmez"
     diyor ve `NOTLAR.md` ile çelişiyor.

## Notlar
- `OZET.md` eski kalmış ("ara durum"). `NOTLAR.md` ise "Ölçülen koşullar: PASS" diyor. İkisi tutarsız.
- `preview_normals.py` önizleme OBJ'sindeki üçgen sarımlarını IQM normallerine göre çeviriyor. Gerekçe makul:
  referans dönüştürücü ters sarım bekliyor. Ama kaç yüzün çevrildiği (`fix_preview` çıktısı) hiçbir loga yazılmıyor.
  Hepsi çevrildiyse sorun yok. Bir kısmı çevrildiyse gerçek ters yüzler önizlemede gizlenmiş olabilir. Bu çıktıyı
  `out/obj_*.log` dosyasına yazmak iyi olur.
- Orta, yüzük ve serçe parmaklar aynı xy yolunu ve aynı yarıçap profilini kullanıyor (`hand_geometry.py:79-86`), bu
  yüzden açıları birebir aynı (70.03/89.18/41.34). Kriteri karşılıyor ama doğal görünmeyebilir.
- `avuc_ici` ve `el_sirti` görüntülerinde parmak dipleri ile avuç arasında ince, sivri üçgen parçaları görünüyor
  (avuç ucundaki kutup kapağı ya da parmak kökü). Öncesinde de vardı.
- `alt` görüntüsünde sağ avuç altında, önkola geçişte belirgin bir boğum/daralma var.
- Sol serçe boşluğu 0.273. Sol el kapsam dışı ve değişmemiş (kriter 5), sonraki görevin konusu.
- `task_audit.py:50` her parçada kutup köşesini `max(ids)+1` ile ekliyor. Elips kapaklı parçalarda bu, bir sonraki
  parçanın ilk köşesi olabilir. Açı ölçümünü pek etkilemez, yine de dikkat.
- Araç kaydı (araclar.log / izin.log) teslimde yok. Çalıştırma iddiaları üretim loglarıyla tutarlı (`uretim.log`,
  `render_*.log`, `dogrulama.txt`).
