# gorev-002 tur 1 incelemesi (claude)
Karar: GECTI

| # | Kriter | Sonuç (GEÇTİ/KALDI) | Kanıt (dosya:satır ya da URL) |
|---|---|---|---|
| 1 | Teslim: `out/models/v_pistol.iqm`, `.png`, `.zsk` | GEÇTİ | Üç dosya `cikti/out/models/` altında var. IQM başlığı geçerli (v2, 120.144 bayt; kendi ayrıştırıcımla okudum). PNG imzası geçerli. |
| 2 | `iqm_check.py` hatasız, tam çıktı `out/dogrulama.txt` | GEÇTİ | `cikti/out/dogrulama.txt`: "RESULT: PASS (0 errors)". Değiştirilmemiş `baglam/soldier/iqm_check.py` ile kendim yeniden çalıştırdım; çıktı aynı, PASS, çıkış kodu 0. |
| 3 | Sekanslar ve süreler (±0,05 s) | GEÇTİ | IQM anim tablosunu kendim okudum: draw 22 kare/60 fps (0,350 s son poz, 0,367 s N/fps), idle 150 kare/60 fps, loop bayrağı açık (2,5 s), fire 16 kare (0,250/0,267 s), reload 97 kare (1,600/1,617 s), holster 16 kare (0,250/0,267 s). İki yorumda da tolerans içinde ve `baglam/weapons_pistol.lua:5` ile uyumlu. Nefes salınımı: `cikti/build_pistol.py:86` (sin, periyot 2,5 s, ±0,035 birim / ±0,12°). Şarjör çıkar/girer: `cikti/out/preview/pistol_reload_detay.png`. |
| 4 | `.zsk` olayları motor biçiminde | GEÇTİ | `cikti/out/models/v_pistol.zsk:10-14`: draw 6 `sound weapons/pistol_slide.wav`, fire 0 `muzzleflash` ve fire 0 `sound weapons/pistol_fire.wav`, reload 15 magout, reload 79 magin. Motor 0. karedeki olayları da tetikliyor: `Quake/r_skel.c:1088` (`t0 == 0.0 && ev->frame == 0`). Olay adları `Quake/r_skel.c:1020` ile uyumlu. |
| 5 | Ataşmanlar `muzzle` (±0,5) ve `eject`, konumları NOTLAR'da | GEÇTİ | `v_pistol.zsk:16-17`; NOTLAR "Ataşmanlar ve koordinatlar" tablosu: muzzle (21,325; −5,272; −4,423), eject (15,700; −6,190; −4,300). IQM köşelerinden kendim doğruladım: namlu ucu silindiri X≈21,29–21,32, Y −5,07…−5,54, Z −4,14…−4,70 (fener bunun altında, Z −5,4…−6,5 ve X ≤ 20,93). Muzzle bu kesitin merkezinde. Eject sürgü kemiğinde ve sağ tarafta (−Y). |
| 6 | Bütçe ≤1.200 üçgen, ≤24 kemik, 256×256 PNG | GEÇTİ | IQM: 1.002 üçgen, 4 eklem (root, wrist, slide, magazine). PNG IHDR 256×256. |
| 7 | Quake koordinatı; `pistol_yerlesim.png` 90° FOV yan yana; bbox piksel farkı NOTLAR'da | GEÇTİ | `cikti/build_pistol.py:166`: kamera (0,0,0), +X'e bakıyor, lens 18 mm / sensör 36 mm = 90° yatay FOV. MDL 0. kare gerçek MDL'den okunuyor: `build_pistol.py:151-158`. Görüntüde iki panel aynı yerleşimde. NOTLAR "Yerleşim karşılaştırması": iki kutu da (491,369)–(672,599), fark 0. Aynı değerler `out/uretim.log` DONE satırında. |
| 8 | Her sekansta el–silah kesişimi 0, yöntem ve tablo NOTLAR'da | GEÇTİ | `cikti/verify_export.py:47-73`: IQM geri okunuyor, nlerp ve skinning uygulanıyor. Her kare ve çeyrek kare (idle sarması dahil), elin tamamı ile silahın tamamı BVH üçgen örtüşmesiyle sınanıyor; kesişim olursa `assert` hata veriyor. Sonuç `out/uretim.log` "IQM READBACK" satırında: tüm sekanslarda 0. NOTLAR'da tablo ve yöntem var. |
| 9 | Korunacak tasarım önizlemelerde görünür | GEÇTİ | Kısa tırnaklar ve kavisli tetik: `pistol_tirnaklar.png`. Fire'da el ve silah birlikte geri tepiyor, sürgü geride (namlu açıkta kalıyor): `pistol_fire_detay.png` ve `pistol_detay.png` karşılaştırması. idle, fire tepe karesi ve reload orta karesi: `pistol_idle.png`, `pistol_fire.png`, `pistol_reload.png`, `pistol_reload_detay.png` (şarjör dışarıda). |
| 10 | NOTLAR: sekans tablosu, olaylar, ataşmanlar, sayılar, tek komutla üretim | GEÇTİ | `cikti/NOTLAR.md`: hepsi var. Tek komut `cikti/build.ps1`: TEMP/TMP `build/tmp` klasörüne yönleniyor, Blender `-b --factory-startup` ile çalışıyor, ardından `iqm_check` geliyor. Yollar `ROOT=Path(__file__)` ile göreli (`build_pistol.py:9-14`). |

## Başarısız kriterler için düzeltme
Yok

## Notlar
- Klasörde araç kaydı yok: ne `araclar.log` ne `izin.log`. "Çalıştırdım" iddiaları bu yüzden kayıtla karşılaştırılamadı. Bunun yerine çıktı dosyalarını (`out/uretim.log`, `out/dogrulama.txt`, önizlemeler) inceledim ve `iqm_check.py`'yi kendim çalıştırdım.
- `out/uretim.log` ve `out/dogrulama.txt` UTF-16 (PowerShell `Tee-Object`) kodlamasında. Sıradan araçlarla okunurken karakterler aralıklı görünüyor. İleride `-Encoding utf8` ya da `Out-File -Encoding utf8` önerilir.
- Kabza X/Y'de 0,60 katsayısıyla daraltılmış (`build_pistol.py:39-40`). Bu, kesişim sıfırını sağlamak için yapılmış görünür bir tasarım değişikliği. Ekran kutusu değişmemiş, ama görevdeki "görünüş MDL ile aynı kalsın" isteği açısından Emre'nin yan görünüşte onaylaması iyi olur.
- Kesişim testi yalnızca yüzey örtüşmesine bakıyor: elin tamamen kabza içinde kaldığı hacim içerme durumunu yakalamaz. Örnekleme 240 Hz. İşçi bunu kendisi belirtmiş.
- Reload ikinci el olmadan stilize: şarjör 5 birim aşağı inip geri giriyor. Göz kamerasında (`pistol_reload.png`) şarjör ekran dışında kalıyor. Oyun içinde reload'un yalnızca eğilme olarak algılanabileceği kontrol edilmeli.
- Önizlemeler, IQM'nin kendisi yerine Blender kaynak sahnesinden çizilmiş. Ancak bind konum hatası 0 olarak doğrulanmış (`verify_export.py:25`).
- `cikti/__pycache__/` ve `build/tmp/blender_*` ara dosyaları teslim klasöründe kalmış; zararsız.
