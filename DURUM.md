# Zero Engine — durum

Güncelleme: 19 Aralık 2026 (K0 lisans temizliği).

- **Sürüm:** 0.7.1 (`Quake/zero.h`, `ZERO_ENGINE_VERSION`)
- **Son yeşil commit:** `9ff6689` (kapı geçti: 64 bit derleme, e1m1 1422 kare ve e1m2 900 kare iz AYNI, motorsuz testler)
- **K0:** id Software dosyaları (`zero_test1.bsp/.lit`, `palette.lmp`, eski `quakespasm.pak` ve `.ent` dosyaları) bütün geçmişten çıkarıldı.
  Yedek: `C:\Quake Zero\zero_engine\yedek_k0_oncesi.bundle`.

## Kapı (şimdilik elle; S0'da tek komut olacak)

1. Derleme (MSYS2): `C:\msys64\usr\bin\bash.exe -lc` ile `MSYSTEM=MINGW64`,
   `cd Quake && make -f Makefile.w64 USE_SDL2=1 -j8` — hatasız bitmeli.
2. İz testi: exe `-basedir "C:\Quake Zero" -game qzero -window -nomouse +cl_zpredict 0`
   ile `+map e1m1 +exec win_trace_e1m1.cfg` (qzero'nun kendi e1m1'i ve `scripts` gizli) ve
   `+map e1m2 +exec win_trace_e1m2.cfg`; `qzero\traces\win_*.txt` dosyaları
   `tools/trace/baseline_*_linux.txt` ile satır satır AYNI olmalı (CRLF/LF farkı yok sayılır).
3. Motorsuz testler: `tools/phys`, `tools/pmove`, `tools/lagcomp` (gcc), `tools/weapons` (Lua koşucu),
   `tools/cook` ve `tools/zero_pipeline/test_zmdl_build.py` (`py -3`). Palet yoksa palet testleri atlanır.

## Açık kararlar

- `zero_test1` haritası id dokusu adlarını kullanıyor; M1a'da özgün dokularla yeniden derlenecek.
- GitHub önbelleğinde eski kayıtlar kalabilir; gerekirse GitHub desteğine silme talebi.
- `mg1` klasörü (satın alınmış ek) silinsin mi: Emre'nin kararı.

## Sıradaki kartlar

- **S0:** tek komutluk `kapi`; sabit adlı `zero.exe`; GitHub'da Linux + MinGW derlemesi ve motorsuz testler.
- **M1a:** LibreQuake ile açılış keşfi. İndirme Emre onaylı: `full.zip` (115.678.161 bayt),
  https://github.com/lavenderdotpet/LibreQuake/releases/download/v0.09-beta/full.zip — depoya girmez.
- **M1b:** başsız duman testi + kendi haritamızda iz testi.
