# Zero Pipeline — Blender'dan Quake Zero'ya tek tık

Yazanlar: Antigravity (Blender eklentisi `zero_export.py`), ChatGPT/Codex (`zmdl_build.py`, `zmdl_lod.py`, `mdl2zmesh.py`).
Birleştirme, test ve "Blender'ın kendi Python'unda çalışma" düzeni: Claude.

## Kurulum (bir kez)
1. Blender 5.2 > Edit > Preferences > Add-ons > (sağ üst ok) Install from Disk… > bu klasördeki `zero_export.py`.
2. Eklentiyi işaretle. Başka hiçbir şey kurmaya gerek yok (Python, numpy, Pillow gerekmez; Blender'ın kendi Python'u kullanılır).

## Kullanım
1. Modeli seç (birden çok mesh seçilirse birleştirilir). Doku: malzemenin Base Color'ına bağlı Image Texture (PNG'ye kaydedilmiş ya da pack edilmiş olmalı).
2. Animasyon: timeline marker'ları frame adlarıdır (`walk1`, `walk2`, `pain1`…). QuakeC'de bu sırayla `$frame` yazılır.
3. File > Export > **Zero Engine Model (.json -> .mdl)**.
   - Scale: 1 Blender metresi = 32 Quake birimi (insan ~56 birim boy).
   - Frame step: Quake animasyonları ~10 kare/sn; 24 fps sahnede 2–3 iyi.
   - Group frames: KAPALI bırak (canavarlar/silahlar QuakeC ile kare kare sürülür). Sadece kendi kendine dönen dekor için aç.
   - Generate LOD: açık → `_lod1` (%50) ve `_lod2` (%25) üçgenli kopyalar; motor uzakta otomatik kullanır.
   - Install to game: açık → `C:\Quake Zero\qzero\progs\` içine kopyalar (eskisi `.bak` olur).
4. Oyunu aç; model yerinde.

## Komut satırı
`blender --background model.blend --python zero_export.py -- --out model.json --build --lod --install "C:\Quake Zero\qzero"`
`python zmdl_build.py model.json --lod --report` (ayrı Python kullanılacaksa numpy gerekir)
`python mdl2zmesh.py eski.mdl --out eski.json` (eski bir MDL'yi yeniden işlemek için)
