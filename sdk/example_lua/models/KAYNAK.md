# Modellerin kaynağı

| Dosya | Üretim |
|---|---|
| `v_axe.iqm/.png/.zsk` | Blender betiğiyle sıfırdan üretildi (Antigravity; iskelet ve animasyon görev 005, 26 Ekim 2026). Doku da kodla çizildi. |
| `v_pistol.iqm/.png/.zsk` | Blender betiğiyle sıfırdan üretildi (Antigravity; iskelet ve animasyon görev 003, 26 Ekim 2026). El, bilek ve silah halkalardan örülür; başka bir modelin köşesi kullanılmaz. |

19 Aralık 2026'da depoya girmeden önce yapılan kontrol:

- `tools/idscan.py`: id verisi yok. Bu tarama yalnız Quake 1 dosyalarını tanır, bu yüzden üretim betikleri ayrıca okundu.
- Tabancanın eski doku betiği, elin ilk sürümü için Quake 2'nin blaster dokusundan türetilmiş pikselleri atlasa yazıyordu. El sonradan
  kodla çizilen dokuya geçti, ama eski parça atlasın kullanılmayan köşesinde kalmıştı. Buradaki `v_pistol.png` içinde o köşe düz renge
  boyandı (9.195 piksel). Modelin hiçbir üçgeni orayı kullanmaz, görünüş değişmez. **`qzero\models` içindeki eski kopya dağıtılmamalı.**

Asker modeli `tools/iqm/soldier` içindedir (notları orada), robot `tools/iqm/robot.*`; oyun klasörüne oradan kopyalanırlar.

Robot için 19 Aralık 2026'da, oyuna girmeden önce yapılan kontrol: üretim betiği (Antigravity, görev I) artık bu bilgisayarda yok, o yüzden
dosyaların içine bakıldı. Model 22 düz kutudan oluşur (kutu başına 8 köşe, hepsi eksenlere paralel; 20 kemik, 264 üçgen). Doku 8 düz
renkli, çizgili dört karedir. Başka bir oyundan gelebilecek parça yoktur; `tools/idscan.py` da temiz.
