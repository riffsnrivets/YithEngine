# gorev-009 tur 2 → tur 3 (son tur) düzeltme (yönetici)

Tur 2'de sayılar geçti (en büyük komşu açı 44,66°, parmak açıları/boşlukları, avuç–kabza 0,093, kesişim 0,
sol el değişmedi, `iqm_check` PASS). Bunları **koru**. Kalan iki sorun:

## 1. Avuç hâlâ düz levha gibi görünüyor (asıl iş)
`once_sonra_sag_el_avuc_ici.png` ve `_el_sirti.png`: avuç/el sırtı 3–4 geniş düz panel, dikişleri görünüyor.
Açı ölçütü bunu yakalamıyor; görünümü belirleyen iki şey:

a) **Yumuşak vertex normalleri:** sağ el (avuç, el sırtı, parmaklar, bilek geçişi) **ortak köşeli ve ortalama
   normalli** olsun; yüz başına ayrık (flat) normal ya da gereksiz köşe ayrımı olmasın (UV dikişleri hariç; UV
   dikişinde bile normaller iki tarafta aynı). Tırnaklar ayrı kalabilir. Motor ışığı vertex normallerinden yapar:
   yumuşak normal = yuvarlak görünüm.
   Ölçüt: sağ el yüzeyinde (tırnaklar hariç) aynı konumdaki köşeler arasındaki en büyük normal açısı ≤ 1°;
   komşu köşe normalleri arası en büyük açı ≤ 35°.
b) **Biçim:** avuç boyunca kesit aralığı ≤ 0,35 birim; ortada avuç içi tarafında %8–15 şişkinlik (başparmak
   kökü ve serçe tarafı tümsekleri), bilekte daralma yumuşak (alt görüntüdeki boğum gitsin). En büyük üçgen
   kenarı sağ el yüzeyinde ≤ 0,6 birim.
Sonra `once_sonra_sag_el_*` görüntülerini yeniden üret; sağdaki avuçta düz panel/dikiş görünmemeli.

## 2. Teslim temizliği
- `__pycache__`: Blender kendi Python'unda `PYTHONDONTWRITEBYTECODE`'u yok sayıyor. Blender'a verilen her betiğin
  en başına `import sys; sys.dont_write_bytecode = True` koy ve `build.py` sonunda kalan `__pycache__/` klasörlerini sil.
- `build/diagnose_right.py` ve benzeri teşhis betikleri teslimden çıksın (silinebilir ya da `build/teshis/` altına).
- `OZET.md`'yi son duruma göre güncelle (şu an "ara durum" diyor, NOTLAR ile tutarsız).
- `preview_normals.py` kaç yüzü çevirdiğini `out/obj_*.log`'a yazsın.

Koru: sol el ve sol kol; sekanslar, olaylar, ataşmanlar, kabza, ≤ 24 kemik, ≤ 2.000 üçgen, 256×256 doku.
**Süre:** önce yumuşak normaller (a), üretim + `OZET.md`; kalan sürede biçim (b).
