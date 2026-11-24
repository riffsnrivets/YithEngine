---
isci: agy
tur_siniri: 3
baz: 
derleme: hayir
baglam: C:/Quake Zero/zero_engine/team/X_antigravity/generate_weapon_sounds.py; C:/Quake Zero/zero_engine/team/X_antigravity/out/sound/weapons/pistol_fire.wav; C:/Quake Zero/zero_engine/team/X_antigravity/out/sound/weapons/pistol_slide.wav; C:/Quake Zero/zero_engine/team/X_antigravity/out/sound/weapons/pistol_magout.wav; C:/Quake Zero/zero_engine/team/X_antigravity/out/sound/weapons/pistol_magin.wav; C:/Quake Zero/zero_engine/team/X_antigravity/out/sound/weapons/pistol_dry.wav
izin: ^py\s+-3\s+[A-Za-z0-9_./\\-]+\.py(\s+[^>|&;`]*)?$ ;; ^python\s+[A-Za-z0-9_./\\-]+\.py(\s+[^>|&;`]*)?$
inceleyici: codex
---

> **Kayıt notu (28 Ekim, yönetici):** Bu görevin `durum.json` kaydı, 26 Ekim'de gorev-007 ile paralel
> çalıştırılınca gorev-007'nin dağıtıcısı eski durum kopyasını geri yazdığı için silindi. 28 Ekim'de
> `atolye yeni` aynı numarayı yeniden verip bu dosyanın üzerine yazdı; dosya bu içerikle geri yüklendi.
> `durum.json`'daki gorev-008 satırı ("Görev X1e ...", bekliyor) bu göreve ait değildir ve çalıştırılmamalıdır;
> sağ el işi gorev-009'dur. Bu görevin sonucu: `ciktilar/gorev-008/` (tur-1 takıldı, `son/` yönetici
> düzeltmesi) ve `geribildirim/gorev-008-yonetici.md`. Durum dosyası kurala uygun olarak elle düzenlenmedi.

# Görev S2: tabanca sesleri

## Hedef
Tabanca sesleri oyunda zayıf: Emre'ye göre atış "susturuculu gibi", sürgü sesi duyulmuyor. Sesler senin daha
önce yazdığın sentez betiğiyle üretildi: `baglam/generate_weapon_sounds.py`. Eski dosyalar `baglam/*.wav`.
Betiği kopyalayıp yalnızca **tabanca** seslerini yeniden üret; balta seslerine dokunma (Emre beğendi).
Kayıt ya da başka oyunlardan ses kullanılmaz; yalnızca sentez (Python standart kütüphanesi, `wave`, `math`,
`struct`, `random`). Motor exe'si çalıştırılmaz.

## Kabul kriterleri
1. Çıktılar: `out/sound/weapons/pistol_fire.wav`, `pistol_slide.wav`, `pistol_magout.wav`, `pistol_magin.wav`,
   `pistol_dry.wav`. Hepsi PCM 16 bit mono, 22050 Hz.
2. `pistol_fire.wav`: 0,35–0,7 s; tepe −1 dBFS ile 0 dBFS arası (kırpma yok); ilk 100 ms'nin RMS'i ≥ −10 dBFS;
   saldırı (ilk tepeye varış) ≤ 5 ms; 200 Hz altındaki enerji toplamın en az %20'si (gövdeli "bam") ve
   kuyruk/yankı 150 ms'den uzun.
3. `pistol_slide.wav`: 0,3–0,55 s; iki ayrı metalik "şak" (geri ve ileri), tepeleri arası ≥ 120 ms;
   her birinin tepe seviyesi ≥ −3 dBFS; RMS ≥ −16 dBFS.
4. `pistol_magout.wav` / `pistol_magin.wav`: 0,2–0,45 s; tepe ≥ −3 dBFS; `magin` belirgin bir "klik" ile biter.
   `pistol_dry.wav`: kısa (≤ 0,15 s) kuru tetik sesi.
5. `olcum.py`: bu ölçümleri dosyalardan hesaplayıp `out/olcum.txt`'ye yazan betik; çıktısı teslimde.
6. `OZET.md`: neyi nasıl sentezlediğin, ölçüm tablosu, yeniden üretme komutu.

## Kapsam
- Dokunma: çalışma klasörü dışı; balta sesleri.
- Koru: hazır ses örneği yok, başka oyunlardan parça yok.
