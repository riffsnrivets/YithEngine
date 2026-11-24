---
isci: codex
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/team/ZSKEL_SPEC.md; C:/Quake Zero/zero_engine/src/tools/iqm/soldier; C:/Quake Zero/zero/progs/v_axe.blend; C:/Quake Zero/zero/progs/v_axe.mdl; C:/Quake Zero/zero/progs/ravens_fury_axe_texture.png; C:/Q zero notes/Quake Zero Notes/Raven's Fury Axe.md; C:/Q zero notes/Quake Zero Notes/attachments/axe_engine_idle_current.png; C:/Q zero notes/Quake Zero Notes/attachments/axe_engine_swing_current.png; C:/Quake Zero/zero_engine/src/sdk/example_lua/scripts/server/weapons_axe.lua; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/build_pistol.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/verify_export.py; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/build.ps1; C:/Quake Zero/zero_engine/src/ciktilar/gorev-002/tur-1/NOTLAR.md
inceleyici: claude
goruntuler: out/preview/*.png
---

# Görev X2: iskeletli balta görünüş modeli — Raven's Fury (IQM)

(Bu görev önce iki silahla birlikte agy'ye verilmişti; agy turu boş zaman aşımıyla iptal edildi.
Tabanca ayrı görevde, gorev-002, Codex tarafından yapıldı ve geçti. Şimdi yalnızca balta.)

## Hedef
Zero Engine'in Lua baltası birinci şahıs görünüş modeli olarak iskeletli IQM + `.zsk` + PNG istiyor.
Oyunda yer tutucu olarak eski MDL duruyor (`baglam/v_axe.blend`, `baglam/v_axe.mdl`: kadın operatif eli
+ Raven's Fury baltası, 9 pozluk kare animasyonu). Bu modelin kemikli, ara değerlenen sekanslı ve olaylı
sürümünü üret. Görünüş ve ekran yerleşimi Emre'nin onayladığı MDL ile aynı kalsın.

- Format: `baglam/ZSKEL_SPEC.md`. Çalışan örnek hat: `baglam/soldier/` (`zero_export_skel.py`, `iqm_check.py`).
- **Doğrudan örnek:** tabancanın geçen hattı `baglam/build_pistol.py`, `verify_export.py`, `build.ps1`,
  `NOTLAR.md` (gorev-002). Aynı yaklaşımı baltaya uygula.
- Tasarım ve korunacaklar: `baglam/Raven's Fury Axe.md` (9 pozluk iki saldırı rotası, temas zamanlaması,
  önkol düzeltmesi). Oyun içi görünüm: `baglam/axe_engine_idle_current.png`, `axe_engine_swing_current.png`.
- Oyun değerleri: `baglam/weapons_axe.lua` (draw 0,3 · holster 0,25 · fire 0,5 · hit_delay 0,2).
  Motor sekansları **adıyla** çağırır; iki vuruşu sırayla `swing1` / `swing2` adıyla oynatır.

**Blender:** `C:\Program Files\Blender Foundation\Blender 5.2\blender.exe`, yalnızca `-b --factory-startup`.
Kum havuzu yalnızca bu klasöre yazar: Blender'dan önce `TEMP`/`TMP`'yi klasör içine yönlendir, küçük resim
yazımını kapat (tabanca hattındaki gibi). Günlükleri UTF-8 yaz (`Tee-Object` UTF-16 yazıyor; `Out-File
-Encoding utf8` kullan). Motor exe'sini çalıştırma.

**Tabancadan ders:** el–silah kesişimini sıfırlamak için tabancanın kabzası %40 inceltildi ve bu görünür bir
tasarım değişikliği oldu. Baltada kesişimi önce **parmak/avuç pozuyla** çöz; balta sapı, ağız, X bantları
ve topuzun ölçüsünü değiştirme. Mecbur kalırsan değişikliği NOTLAR'da sayıyla ve önce/sonra görüntüsüyle yaz.

## Kabul kriterleri
1. Teslim: `out/models/v_axe.iqm`, `out/models/v_axe.png`, `out/models/v_axe.zsk`.
2. `iqm_check.py` doğrulaması hatasız; tam çıktı `out/dogrulama.txt` (UTF-8).
3. Sekanslar ve süreleri (±0,05 s): `draw` 0,30 · `idle` döngü, 2–3 s, hafif salınım · `swing1` 0,50 ·
   `swing2` 0,50 · `holster` 0,25. `swing1` ve `swing2` farklı rotalar (eski MDL'nin A ve B saldırıları:
   hazırlık → temas → devam → toparlanma); temas pozu 0,20 s civarında.
4. `.zsk` olayları, motor biçiminde: `swing1` ilk karede `sound weapons/axe_swing1.wav`, `swing2` ilk karede
   `sound weapons/axe_swing2.wav`. Vuruş sesi/hasar Lua'da; ek olay gerekmez. Ses dosyalarını üretme.
5. Ataşman: `blade` (ağız ortası). Konumu NOTLAR'da sayıyla.
6. Bütçe: ≤ 1.500 üçgen, ≤ 24 kemik, doku 256×256 PNG.
7. Ekran yerleşimi: Quake görünüş modeli koordinatı (orijin göz, +X ileri, +Y sol, +Z yukarı).
   `out/preview/axe_yerlesim.png`: 90° FOV, gözden bakış; yeni `idle` ile eski MDL'nin 0. karesi yan yana;
   ekran kutusu piksel farkı NOTLAR'da.
8. Her sekansta el–balta kesişimi 0 (tabancadaki `verify_export.py` yöntemiyle, IQM geri okunarak); tablo NOTLAR'da.
9. Korunacak tasarım, `out/preview/` görüntülerinde: içbükey hilal ağız, sapı saran dört kalın X bandı,
   kuzgun kafalı topuz, rune işlemeleri, kısa tırnaklar; önkol vuruşta kırılmaz/yay çizmez.
   En az: `idle`, `swing1` temas karesi, `swing2` temas karesi, yan görünüş.
10. `NOTLAR.md`: sekans tablosu (kare, fps, süre, temas karesi), olaylar, ataşman, üçgen/kemik sayısı,
    tasarımda değişen bir şey varsa sayıyla, tek komutla yeniden üretim.

## Kapsam
- Dokunma: çalışma klasörü dışındaki hiçbir şey; motor exe'si çalıştırılmaz.
- Koru: Quake/id ya da başka oyunların model, doku, ses dosyalarından parça alınmaz. Half-Life/Valve kodu
  yok. Temel `baglam/v_axe.blend` (Emre'nin özgün işi).
