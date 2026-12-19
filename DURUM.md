# Zero Engine — durum

Güncelleme: 19 Aralık 2026 (M1b: penceresiz duman testi, kendi haritamızda iz).

- **Sürüm:** 0.7.1 (`Quake/zero.h`, `ZERO_ENGINE_VERSION`)
- **Son yeşil commit:** `5ebc709` (`kapi` yeşil)
- **Exe:** adı artık hep `zero.exe`. `kapi` yeşilse `zero_engine\zero.exe` yenilenir; bütün `.bat` kısayolları onu açar.
- **K0:** id Software dosyaları (`zero_test1.bsp/.lit`, `palette.lmp`, eski `quakespasm.pak` ve `.ent` dosyaları) bütün geçmişten çıkarıldı.
  Yedek: `C:\Quake Zero\zero_engine\yedek_k0_oncesi.bundle`. Bilgisayardaki eski dosyalar (705 MB, `mg1` dahil) silindi.

## Kapı

Depo kökünde tek komut: `.\kapi.cmd` (yaklaşık 3 dakika; oyun kapalı olmalı, iz testi sırasında oyun penceresi açılır).
Son satır `KAPI YEŞİL` değilse commit yok. Günlükler: `.kapi\*.log`. Ayrıntı: `tools/kapi.py`.

- 64 bit derleme, e1m1 (1422 kare), e1m2 (900 kare) ve `zero_test1` (2000 kare) izi, bütün motorsuz testler, depoda id verisi taraması (`tools/idscan.py`,
  içeriğe bakar; ada değil).
- Belge denetimleri: `tools/api_check.py` (`sdk/LUA_API.md` motorla aynı mı), `tools/maps/fgd_check.py` (TrenchBroom ayarı
  haritalarımızdaki bütün sınıfları tanıyor mu). Lua'ya işlev ya da haritaya sınıf ekleyen, belgeyi de günceller.
- Duman testi (motor penceresiz, `-dedicated`): `zero_test1` 8 askeriyle ve LibreQuake'in 41 haritasının hepsi açılıyor mu.
- `zero_test1` izi ve duman testi id verisi kullanmaz (LibreQuake + `sdk/example_lua`). Ayrıntı: `tools/trace/README.md`.
- İzler geçici klasörde koşar; `qzero` içinde hiçbir şey gizlenmez. `id1`, `qzero\maps\e1m2`, `qzero\models` içindeki
  `v_axe` ile `v_pistol` ve LibreQuake gerekir.
- `--temiz`: baştan derler. `--motorsuz`: yalnız motorsuz testler ve id taraması (GitHub bunu koşar).
- GitHub'da Quake paleti olmadığı için `test_zmdl_build` (14 test) orada atlanır; bu bilgisayarda koşar.
- Kapıda olmayan eski testler: `tools/dsp/test_m_dsp.py`, `tools/sound/soldier/test_soldier_lua.py`
  (depoda olmayan klasörleri arıyorlar).

## Çalışma düzeni

- Codex ve agy gerektiğinde tek seferlik kullanılabilir (Emre, 19 Aralık 2026). İşi kim yazarsa yazsın kabul her zaman kapıdan geçer.

## LibreQuake bulguları (M1a)

- Yeri: `C:\Quake Zero\librequake\v0.09-beta\full\id1` (depoda değil). Motor kod değişikliği gerekmeden açılıyor:
  `zero.exe -basedir "C:\Quake Zero\librequake\v0.09-beta\full"`.
- Denenenler: 7 LibreQuake haritası (`start`, `lq_e0m1`, `lq_e1m1`, `lq_e2m4`, `lq_e4m5`, `lq_end`, `lqdm1`) ve kendi haritalarımız
  (`zero_test1`, `e1m1`, `e1m2`; askerler, silahlar ve jetonlar dahil). Hepsi yüklendi ve çizildi.
- Zararsız eksikler: 5 ses dosyası yok; `default.cfg` başka motorların komutlarını da yazdığı için konsolda "Unknown command" satırları çıkıyor.
- Harita adları farklı (`e1m1` yerine `lq_e1m1`) ve `progs.dat` farklı: id ile kaydedilmiş izler LibreQuake ile karşılaştırılamaz.
- `zero_test1` artık yalnız kendi dokularımızı kullanıyor; derlenmiş hali `sdk/example_lua/maps` içinde.

## Açık kararlar

- LibreQuake'in `gfx/palette.lmp` ve `gfx/pop.lmp` dosyaları id'ninkiyle birebir aynı (idscan buldu). LibreQuake `pop.lmp` için GPL2 diyor.
  Oyunla birlikte dağıtmadan önce karar verilmeli.
- `qzero\progs` içindeki 20 `*_lod1/_lod2.mdl`, id modellerinden sadeleştirildi: dağıtılamaz. Değiştirilmiş oldukları için idscan bulamaz.
- `sdk/example_lua` depodaki dosyalarla tek başına açılmıyor: `v_axe` ve `v_pistol` modelleri (Antigravity üretti) yalnız
  `qzero\models` içinde. Depoya (herkese açık) konacak mı?
- GitHub önbelleğinde eski kayıtlar kalabilir; gerekirse GitHub desteğine silme talebi.

## Sıradaki kartlar

- M1b bitti; sıradaki kart Emre ile seçilecek. Öneri: silah modelleri depoya girerse duman testi GitHub'da da koşabilir.
