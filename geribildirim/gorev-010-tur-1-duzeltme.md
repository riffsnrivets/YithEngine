# gorev-010 tur 1 → tur 2 (son tur) düzeltme (yönetici)

Tur 1'de geçenleri **koru**: 16 kenar, halka aralığı, avuç açısı 29,9°, kutup, temaslar, kesişim 0, sol el, 2372
üçgen, iqm_check PASS. Yalnız şu üç iş:

## 1. Bilek boğumu (`hand_geometry.py` satır 93–96)
Smoothstep parametresi önkolun tamamına göre hesaplanıyor (`t=(x-(-10.2))/(10.3-(-10.2))`); x=7.5'te u≈0.96,
x=9.2'de u≈0.99 çıkıyor, ara halkalar ara değer almıyor. Değiştir:
- Geçiş başlangıcı `x0 = 5.8`; orada **üçüncü bir halka** ekle (rr=1.0 tarafındaki önkol doğrusundan alınan değer, u=0).
- x0, 7.5, 9.2 halkalarında `t=(x-x0)/(10.3-x0)`, `u=t*t*(3-2*t)`; `rr = lerp(rr_onkol(x), .45, u)`,
  `ee = lerp(ee_onkol(x), .75, u)`. Burada `rr_onkol(x)`/`ee_onkol(x)` önkol halkası (-10.2: 1.0/1.3) ile x=10.3 arasındaki
  mevcut doğrusal değerdir. Böylece önkol doğrusuna teğet başlar, avuca teğet biter.
- Merkezler mevcut `forearm.lerp(wrist, …)` ile kalsın.
Doğrula: `once_sonra_sag_el_alt.png` sonrasında birleşimin üst/alt kenarında kırık yok. Ayrıca sayısal: x0…10.3
arasında ardışık halkalarda `rr` farkının ikinci farkı işaret değiştirmesin (tek tümsek yok); NOTLAR'a yaz.

## 2. Avuç parlaklığı (avuc_ici %192,5)
Önce **ölçümü** doğrula, geometriyi sonra düşün:
- `x1f_audit.py` avuc_ici maskesini ve parmak maskesini `build/teshis/maske_avuc_ici.png` olarak yaz (avuç kırmızı,
  parmak yeşil, üst üste). Maske önkolu (x < 10.3 halkası) içeriyorsa çıkar; ölçüt yalnız x ≥ 10.3 avuç bölgesi.
  Parmak örneği orta+yüzük+serçe olsun, işaret ve başparmak hariç.
- Düzeltilmiş maskeyle fark ≤ %15 ise geometriye dokunma.
- Hâlâ fazlaysa: avucun parmak tarafındaki son 3 halkada köşe normalini, en yakın parmak taban halkasının ortalama
  normaline doğru %0 → %50 harmanla (parmak geometrisi değişmez). Sonra yeniden ölç.
- Yine olmuyorsa ölçüm yöntemini **değiştirme**; NOTLAR'da değerleri ve maske görüntüsünü göstererek yöneticiye sor.

## 3. Temizlik ve kabul hesabı
- Sil: `build/tmp/palm_probe.py`, `build/tmp/weights.py`, `out/palm_probe.log`, `out/collision_probe.json`,
  `out/collision_probe.log`; build'de kullanılmıyorsa `collision_probe.py`. Tur 3 bağlamından gelen `build/teshis/*.py`,
  `out/diagnose_right.log`, `out/normal_probe.log` → NOTLAR'da "tur 3 bağlamından kopya" diye işaretle (silme).
- `report.py`: `whole_right_hand_adjacent_triangle_le_30` kontrolünü `accepted` hesabından çıkar (kapsam yalnız avuç);
  raporda bilgi olarak kalabilir.
- NOTLAR/OZET'i son duruma göre güncelle.

**Süre:** önce 1 ve 3 (hızlı), üret, OZET; sonra 2.
