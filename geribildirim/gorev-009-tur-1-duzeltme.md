# gorev-009 tur 1 → tur 2 düzeltme (yönetici)

Tur 1'deki ölçümlerin çoğu iyi (avuç–kabza 0,093; orta/yüzük/serçe 70/89/41°, boşluk 0,042/0,054/0,067;
başparmak ≤ 8°; kesişim 0; eş düzlemli 0). Bunları **koru**. Yalnızca şunları düzelt, sırayla:

1. **Önce teslim zinciri (5 dk):** `task_audit.py:34` sözdizimi hatasını düzelt. `build.py`/`build.ps1` baştan sona
   çalışsın: IQM, `out/dogrulama.txt` (`baglam/soldier/iqm_check.py`, UTF-8), `out/kabul.json`. Ardından hemen
   `OZET.md` yaz (ara sonuçla), sonra iyileştir.
2. **Kriter 1, avuç yuvarlaklığı:** sağ el yüzeyinde (tırnaklar hariç) en büyük komşu üçgen açısı şu an 55,74° →
   ≤ 45°. Sağ avuç/el sırtı loft'una ara kesit ekle (en az 10 kenar, keskin geçiş yapan kesit arası boşluklara
   ara halka), açının en büyük olduğu kenarları `acceptance_geometry.json`'da listele ve oralara bak. Parmak
   temaslarını bozma (boşluklar ≤ 0,08 kalmalı).
3. **İşaret parmağı:** tetik parmağı olduğu için MCP/PIP/DIP aralığından muaf; tetikte olduğunu göster
   (`once_sonra_sag_el_alt.png` ve NOTLAR'da tetiğe uzaklık).
4. **Kriter 5:** sol el/kol köşelerini `baglam/tur-1-iptal-2/out/models/v_pistol.iqm` ile bind pozunda karşılaştır
   (≤ 0,001). Sol serçe boşluğu 0,273 önceki durumdan geliyorsa böyle kalabilir (sol el bu görevin dışında); NOTLAR'da yaz.
5. **Kriter 7:** `out/preview/once_sonra_sag_el_avuc_ici.png`, `_el_sirti.png`, `_alt.png`, `_goz.png`:
   `baglam/inceleme/iqm2obj.py` (teslim ve `tur-1-iptal-2` IQM'si, `idle 0`) + `baglam/inceleme/el_gorunumleri.py`,
   iki görüntü yan yana.
6. **Kriter 8:** `NOTLAR.md` (ölçüm tablosu, "işaret no → ne yapıldı", tek komut). `__pycache__/`, `diagnose_*.py`
   gibi teşhis betikleri ve ara dosyalar teslimde kalmasın (gerekirse `build/` altına taşı).

Koru: sol el ve sol kol; sekanslar, olaylar, ataşmanlar, kabza, ≤ 24 kemik, ≤ 2.000 üçgen, 256×256 doku.
