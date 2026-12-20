# M4: basamak 4 hızı (20 Aralık 2026)

**Sonuç: ölçüt geçti.** Ortalama yaklaşık 508 kare/sn (ölçüt 60). Üç koşuda 16,7 ms'yi aşan tek kare yok.

| Bölüm | Ortalama (kare/sn) | En yavaş %1 (kare/sn) | En uzun kare (ms) |
|---|---|---|---|
| `oda1` | 506 - 512 | 330 - 348 | 6,1 |
| `oda1`, yalnız çatışma | 507 - 513 | 340 - 344 | 6,1 |
| `oda2` | 506 - 509 | 312 - 349 | 9,5 |
| `oda2`, yalnız çatışma | 504 - 509 | 305 - 353 | 9,5 |

Aralıklar üç koşunun en düşük ve en yüksek değeri; en uzun kare üç koşunun en kötüsü. Koşu başına `oda1` yaklaşık 30 sn (15 bin kare),
`oda2` yaklaşık 60 sn (30 bin kare). "En yavaş %1": en uzun karelerin yüzde birinin ortalaması.

- **Bilgisayar:** NVIDIA GeForce RTX 3050 Ti Laptop (sürücü 537.70), Intel i5-12500H, fişe takılı, Windows güç planı "Dengeli".
- **Görüntü:** 1920x1200, tam ekran, 165 Hz, vsync kapalı, 2x kenar yumuşatma, `r_scale 1`.
- **Ayar:** `z_quality 4`, `z_autoquality 0` (basamak koşu ortasında değişmesin), `host_maxfps 1000`, `-nosplash`.
- **Sürüm:** `ciktilar/yith_ornek_1.0.0-rc.zip` içindeki `yith.exe` (08abbe2), boş bir klasöre açılmış hâliyle.

## Yöntem

`py -3 tools/oyun/hiz.py 3`. Bot iki bölümü gerçek zamanlı oynar; düşmanlar, ateş, namlu ışığı ve sesler açık. Her karenin süresi motorun kendi
kare süresidir. "Çatışma", botun son bir saniye içinde ateş ettiği karelerdir. Bot her vuruştan sonra iyileştirilir ki koşu yarıda kalmasın.

## Sınırlar

- Yalnız bu bilgisayar ölçüldü; daha zayıf bir ekran kartı için bir şey söylemez.
- Oyuncunun varsayılan ayarı `host_maxfps 72`: normal oyunda sayaç 72'de durur.
- Motor 20 ms'den kısa her karede yaklaşık 1 ms uyur (`sys_throttle`). 508 sayısı büyük ölçüde bu bekleyiştir, ekran kartının sınırı değil.
- Araç yazılırken üç koşu yarıda kaldı. İkisi araçtandı: Lua belleği doldu; `god` bölüm geçişinde düştüğü için bot öldü. Üçüncüsünde bot `oda1`'de
  ilerlemedi; nedeni bulunamadı, sonraki dört koşuda olmadı. O koşuda durum satırı yoktu, araç artık her 5 saniyede yazıyor.
