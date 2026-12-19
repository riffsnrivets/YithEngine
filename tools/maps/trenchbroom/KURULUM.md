1. Emre, TrenchBroom'u kapat; bu dizindeki `ZeroEngine` klasörünü `%APPDATA%\TrenchBroom\games` içine kopyala (gerekirse `games` klasörünü oluştur).
2. Son durumda `games\ZeroEngine\GameConfig.cfg` ve `games\ZeroEngine\zero.fgd` yan yana bulunmalı.
3. TrenchBroom'u aç; Preferences → Games bölümünde `Zero Engine` seç ve Game Path alanını `C:\Quake Zero` yap; oyun alt klasörü `qzero` olarak ayarlıdır.
4. `tools/maps/zero_test1/zero_test1.map` dosyasını açarken oyun olarak `Zero Engine`, biçim olarak `Standard` seç; yeni haritalarda `Valve` (Valve 220) de kullanılabilir.
5. Entity Browser → Settings altında `zero.fgd` tanımını seç; varlıkları menüden veya sürükleyerek yerleştir, `func_*` ve `trigger_*` sınıfları için fırça oluştur.
6. Kendi doku WAD dosyalarını `wad` alanından ekle; varlık önizlemeleri renkli kutulardır, Lua varlıkları oyunda SDK sunucu betiklerini gerektirir.
7. Depo kökünde `py -3 tools/maps/fgd_check.py` çalıştır; beklenen sonuç `0 sorun`dur. Ayar biçimi: [TrenchBroom kılavuzu](https://trenchbroom.github.io/manual/latest/#game-configuration-files).
