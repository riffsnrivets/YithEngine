# Zero Engine — durum

Güncelleme: 19 Aralık 2026 (S0: tek komutluk kapı).

- **Sürüm:** 0.7.1 (`Quake/zero.h`, `ZERO_ENGINE_VERSION`)
- **Son yeşil commit:** `2cc24cd` (`kapi` yeşil; GitHub'da Linux, MinGW ve motorsuz testler yeşil)
- **Exe:** adı artık hep `zero.exe`. `kapi` yeşilse `zero_engine\zero.exe` yenilenir; bütün `.bat` kısayolları onu açar.
- **K0:** id Software dosyaları (`zero_test1.bsp/.lit`, `palette.lmp`, eski `quakespasm.pak` ve `.ent` dosyaları) bütün geçmişten çıkarıldı.
  Yedek: `C:\Quake Zero\zero_engine\yedek_k0_oncesi.bundle`. Bilgisayardaki eski dosyalar (705 MB, `mg1` dahil) silindi.

## Kapı

Depo kökünde tek komut: `.\kapi.cmd` (yaklaşık 2 dakika; oyun kapalı olmalı, iz testi sırasında oyun penceresi açılır).
Son satır `KAPI YEŞİL` değilse commit yok. Günlükler: `.kapi\*.log`. Ayrıntı: `tools/kapi.py`.

- 64 bit derleme, e1m1 (1422 kare) ve e1m2 (900 kare) izi, bütün motorsuz testler.
- İzler geçici klasörde koşar; `qzero` içinde hiçbir şey gizlenmez. `id1` ve `qzero\maps\e1m2` gerekir.
- `--temiz`: baştan derler. `--motorsuz`: yalnız motorsuz testler (GitHub bunu koşar).
- GitHub'da Quake paleti olmadığı için `test_zmdl_build` (14 test) orada atlanır; bu bilgisayarda koşar.
- Kapıda olmayan eski testler: `tools/dsp/test_m_dsp.py`, `tools/sound/soldier/test_soldier_lua.py`
  (depoda olmayan klasörleri arıyorlar).

## Açık kararlar

- `zero_test1` haritası id dokusu adlarını kullanıyor; M1a'da özgün dokularla yeniden derlenecek.
- GitHub önbelleğinde eski kayıtlar kalabilir; gerekirse GitHub desteğine silme talebi.

## Sıradaki kartlar

- **M1a:** LibreQuake ile açılış keşfi. İndirme Emre onaylı: `full.zip` (115.678.161 bayt),
  https://github.com/lavenderdotpet/LibreQuake/releases/download/v0.09-beta/full.zip — depoya girmez.
- **M1b:** başsız duman testi + kendi haritamızda iz testi.
