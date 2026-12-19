# Görev U — Test Haritası `zero_test1` (`NOTLAR.md`)

> **M1a notu (19 Aralık 2026):** Harita artık yalnız kendi dokularımızı kullanır. Altı id dokusunun yerine aynı boyutta, kodla çizilen `zt_tech`, `zt_door`, `zt_plat_top`, `zt_plat_side`, `*water_zt`, `*slime_zt` geldi (`gen_textures.py`). 26 dokunun hepsi `zero_test1.wad` içinde; derlemek için `build_map.cmd` ve ericw-tools yeter. Çıktı `sdk/example_lua/maps/` klasörüne yazılır. Geometri değişmedi (834 yüzey). Aşağıdaki özgün teslim notu eski doku çıkarma adımlarını ve klasörleri anlatır.

## 1. Teslim Edilen Dosyalar ve Özet

Tüm çalışmalar yalnızca `C:\Quake Zero\zero_engine\team\U_antigravity\` dizininde yürütülmüş, motor `.exe`'leri çalıştırılmamış ve harita `C:\Qtools\tools\ericw-tools\bin\` (`qbsp`, `vis`, `light`) ile sıfır sızıntı (`0 leak`) ve sıfır uyarıyla derlenmiştir:

- **Kaynak ve Derlenmiş Harita Dosyaları**:
  - `zero_test1.map`: Standart Quake / TrenchBroom `.map` kaynak dosyası (`201` dünya brush'ı + `2` fırça varlığı = toplam **`203` brush** `< 2000`, `66` entity).
  - `maps\zero_test1.bsp`: Derlenmiş BSP29 harita dosyası (`317,760` bayt — tüm dokular gömülü, tam `vis` PVS verisi ve ışık haritaları dahil).
  - `maps\zero_test1.lit`: Renkli ışık haritası (`180,815` bayt — her test bölümünü kendi ışık rengiyle ayıran RGB lightmap).
  - `maps\zero_test1.prt`: Portal dosyası (`135 vis leafs`, `320 vis portals` — sızıntı yok).
- **Derleme Betiği ve Görseller**:
  - `build_map.cmd`: `id1\PAK0.PAK` içinden derleme anında geçici doku çıkarıp iş bitince silen (dağıtıma telifli `.wad` bırakmayan) ve `qbsp -leaktest` $\rightarrow$ `vis` $\rightarrow$ `light -extra4 -bounce -lit` adımlarını çalıştıran betik.
  - `zero_test1_plan.png`: TrenchBroom tarzı 2B üstten görünüş (XY ortografik plan, `1920×1560`), tüm bölümlerin sınırlarını, varlıklarını ve `setpos` koordinatlarını gösterir.
  - `generate_zero_test1.py`: `zero_test1.map` ve `zero_test1_plan.png` dosyalarını üreten betik.

---

## 2. Bölümlerin Giriş Koordinatları (`setpos` Tablosu)

Her bölüm hem **farklı duvar/zemin dokusuyla** hem de **kendine özgü ışık rengiyle (`_color`)** ayrılmıştır. Konsoldan doğrudan ışınlanmak için aşağıdaki `setpos` komutları kullanılabilir:

| Bölüm # | Bölüm Adı | Konsol Komutu (`setpos x y z`) | Bakış Açısı (`yaw`) | Işık Rengi (`_color`) | Zemin / Duvar İşaret Dokusu | Test Edilen Özellik |
|---:|---|---|---:|---|---|---|
| **1** | **Başlangıç Odası + Mermi İzi Duvarı** | `setpos -160 0 24` | `0°` (+X Doğu) | Sıcak Beyaz (`1.00 0.95 0.84`) | `tile_bge` / Güneyde düz `wall_bge` pano | Başlangıç silahları (`supershotgun`, `nailgun`), cephane ve Güney duvarında (`Y=-248`) 384×128 tek dokulu mermi izi (`decal`) test panosu |
| **2** | **Basamak Koridoru (8, 16, 18, 20, 24u)** | `setpos -200 368 24` | `90°` (+Y Kuzey) | Kehribar Sarısı (`1.00 0.78 0.32`) | `grate_flr` / `tile_ylw` (≤18) & `carpet_red` (≥20) | Quake `STEPSIZE = 18`: 8, 16, 18 birim basamaklar yürüyerek çıkılır; 20 ve 24 birim basamaklar zıplamadan çıkılmaz (hem ardışık merdiven hem `Z=0`'dan tekil bloklar) |
| **3** | **Rampalar (30°, 45°, 50° Yan Yana)** | `setpos 180 368 24` | `90°` (+Y Kuzey) | Buz Mavisi (`0.45 0.88 1.00`) | `tile_bge` (30°), `tile_ylw` (45°), `carpet_red` (50°) | Yan yana 3 eğimli rampa: **30°** (`160×92`) ve **45°** (`128×128`, $n_z=0.7071\ge 0.7$) yürünür; **50°** (`112×134`, $n_z=0.641<0.7$) yürünmez |
| **4** | **Su Havuzu (128 Derin) + Slime Havuzu** | `setpos 512 -224 24` | `270°` (-Y Güney) | Su/Slime Yeşili (`0.35 1.00 0.58`) | `*water_zt` (`256×320×128`) & `*slime_zt` (`96×192×64`) | 128 birim derin su havuzu (`Z=-128..0`), tüm kenarlarından su zıplaması (`CheckWaterJump`) ile çıkılabilir + su altı DSP filtresi; yanında `*slime_zt` havuzu |
| **5** | **Asansör (`func_plat`) + Kapı (`func_door`)** | `setpos 656 88 24` | `90°` (+Y Kuzey) | Endüstriyel Turuncu (`1.00 0.58 0.22`) | `zt_door` kapı, `zt_plat_top` / `zt_plat_side` asansör | Girişte yatay sürgülü `func_door` (`angle 0`, `speed 160`); içeride `height 128` dikey `func_plat` (`Z=0` $\rightarrow$ `Z=128` üst balkon) — hareketli platform istemci tahmini testi |
| **6a** | **Atış Galerisi (1024u Salon, 5 Asker, Kolonlar)** | `setpos 880 0 24` | `0°` (+X Doğu) | Taktik Kırmızı/Beyaz (`1.00 0.38 0.36`) | `asphalt` zemin, `container_b/r` siper kolonları | Tam **1024 birim** (`X=832..1856`) uzunluğunda salon; sonda oyuncuya dönük (`angle 180`) **5 adet `monster_soldier_lua`**, ara mesafelerde (`X=1152`, `X=1440`) 4 siper/görüş kesme kolonu |
| **6b** | **Dar Ragdoll Koridoru (3 Asker Yan Yana)** | `setpos 1008 376 24` | `0°` (+X Doğu) | Taktik Kırmızı (`1.00 0.38 0.36`) | `brick_dk` duvar, `pit_conc` zemin (`112u` genişlik) | `112` birim genişliğinde dar koridorda (`X=1344, Y=344/376/408`) yan yana **3 adet `monster_soldier_lua`** — ragdoll uzuvlarının yakın duvarlara çarpması testi |
| **7a** | **Yankı Odası 1 — Küçük Beton Oda (DSP)** | `setpos -416 -128 24` | `180°` (-X Batı) | Akustik Mor (`0.78 0.48 1.00`) | `concrete` / `concrete_dk` (`192×192×112`) | `snd_zero_dsp` **Küçük Oda (`small_room`)** ön ayarı + `ambient_comp_hum` |
| **7b** | **Yankı Odası 2 — Dar Boru Koridor (DSP)** | `setpos -416 -336 24` | `270°` (-Y Güney) | Akustik Mor (`0.78 0.48 1.00`) | `rust_plate` / `grate_flr` (`96×512×96`) | `snd_zero_dsp` **Koridor (`corridor`)** ön ayarı + `ambient_drip` |
| **7c** | **Yankı Odası 3 — Büyük Salon (DSP)** | `setpos -416 -928 24` | `225°` (Güneybatı) | Akustik Mor (`0.78 0.48 1.00`) | `brick_dk` / `pit_conc` (`832×544×448` yüksek tavan) | `snd_zero_dsp` **Büyük Salon (`large_hall`)** ön ayarı + `ambient_drone` |
| **8** | **Uçurum Kenarı (Korkuluksuz, -256 Düşüş)** | `setpos -448 200 24` | `180°` (-X Batı) | Gökyüzü Mavisi (`0.38 0.68 1.00`) | `asphalt` üst seki, `hazard` uçurum kenarı (`X=-576`) | `X=-576` hizasında korkuluksuz uçurum kenarı (`edge friction` testi) ve aşağıda `Z=-256` taban (kuzey duvarında `Z=-256`'dan `Z=0`'a geri çıkış merdiveni mevcuttur) |

---

## 3. Varlık (Entity) Listesi (Toplam 66 Entity)

Haritada `monster_soldier_lua` dışında hiçbir canavar sınıfı kullanılmamıştır:

| Sınıf Adı (`classname`) | Adet | Konumlar / Açıklama |
|---|---:|---|
| `worldspawn` | 1 | `wad = "zero_test1.wad"`, `_minlight = 18` |
| `info_player_start` | 1 | `(-160, 0, 24)`, `angle = 0` (Bölüm 1 — Başlangıç Odası) |
| `info_player_deathmatch` | 1 | `(-160, 64, 24)`, `angle = 0` |
| `weapon_supershotgun` | 1 | `(-48, -64, 24)` (Bölüm 1) |
| `weapon_nailgun` | 1 | `(-48, 64, 24)` (Bölüm 1) |
| `item_shells` | 3 | `(-112, -96, 24)`, `(16, -96, 24)` (Bölüm 1), `(880, -160, 24)` (Bölüm 6a) |
| `item_spikes` | 3 | `(-112, 96, 24)`, `(16, 96, 24)` (Bölüm 1), `(880, 160, 24)` (Bölüm 6a) |
| `item_armor1` | 1 | `(-160, -144, 24)` (Bölüm 1 — Yeşil Zırh) |
| `item_armor2` | 1 | `(656, 568, 152)` (Bölüm 5 — `func_plat` üst balkonu, Sarı Zırh) |
| `item_health` | 3 | `(352, -256, 24)` (Bölüm 4), `(528, 568, 152)` (Bölüm 5), `(880, -208, 24)` (Bölüm 6a) |
| `func_door` | 1 | Bölüm 5 girişinde sürgülü kapı (`X: 592..720, Y: 144..176, Z: 0..112`, `angle=0`, `speed=160`, `lip=8`) |
| `func_plat` | 1 | Bölüm 5 dikey asansör (`X: 592..720, Y: 368..496, Z: 0..128`, `height=128`, `speed=150`) |
| `monster_soldier_lua` | **8** | **Bölüm 6a (5 adet, `angle=180`)**: `(1760, -160, 24)`, `(1760, -80, 24)`, `(1760, 0, 24)`, `(1760, 80, 24)`, `(1760, 160, 24)`<br>**Bölüm 6b Dar Koridor (3 adet yan yana, `angle=180`)**: `(1344, 344, 24)`, `(1344, 376, 24)`, `(1344, 408, 24)` |
| `ambient_comp_hum` | 1 | `(-416, -128, 48)` (Bölüm 7a — Küçük Beton Oda) |
| `ambient_drip` | 1 | `(-416, -544, 48)` (Bölüm 7b — Dar Boru Koridor) |
| `ambient_drone` | 1 | `(-736, -1136, 64)` (Bölüm 7c — Büyük Salon) |
| `light` | 37 | Her bölüme özel `_color` değerleriyle yerleştirilmiş noktasal ışık kaynakları |

---

## 4. Derleme Süreleri, Geometrik Sınırlar ve Çıktı Özeti (`build_map.cmd`)

- **Geometrik Sınırlar**:
  - Harita dış zarfı: `X: -1168 .. +1872` (`3040` birim), `Y: -1424 .. +1168` (`2592` birim), `Z: -272 .. +464` (`736` birim) $\rightarrow$ **`4096³` sınırının tamamıyla içinde**.
  - Toplam Brush Sayısı: **`203`** (`201` worldspawn + `1` `func_door` + `1` `func_plat`) $\rightarrow$ **`< 2000` sınırının çok altında**.
- **Derleme Komutları ve Süreleri**:
  1. `qbsp.exe -nopercent -leaktest -wadpath "C:\Qtools\src\textures" zero_test1.map maps\zero_test1.bsp`
     - Süre: **`0.093 saniye`**
     - Sonuç: **0 uyarı, 0 sızıntı (leak yok)**, `356 planes`, `834 faces`, `135 vis leafs`, `320 vis portals`, `26 textures`.
  2. `vis.exe maps\zero_test1.bsp`
     - Süre: **`0.100 saniye`** (16 iş parçacığı, `testlevel = 4` tam görünürlük hesabı)
     - Sonuç: `average leafs visible: 44`, `visdatasize: 1894 bytes`.
  3. `light.exe -extra4 -bounce -lit maps\zero_test1.bsp`
     - Süre: **`0.841 saniye`** (Embree raytracing, `4x4` süper örnekleme + `1` sekme dolaylı aydınlatma + `.lit` renkli ışık haritası)
     - Sonuç: `lightdatasize: 60269 bytes`, `maps\zero_test1.bsp` ve `maps\zero_test1.lit` üretildi.
  - **Toplam Derleme Süresi**: **`1.034 saniye`**.
