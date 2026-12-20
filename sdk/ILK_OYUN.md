# İlk oyunun

Lua biliyorsan bu kılavuzla örnek oyunu kopyalayıp kendi ilk bölümünü yapabilirsin.
Sonuç: güçlü bir tabanca, yeni cephane kutusu, hızlı robot ve üç bölümlük bir oyun.
Kaynaklar: `sdk/example_lua/README.md`, `sdk/LUA_API.md`, `sdk/example_lua/scripts/`,
`tools/maps/trenchbroom/KURULUM.md` ve `tools/maps/oda/`.

Gerekenler: çalışan Yith Engine, Python 3, TrenchBroom, ericw-tools ve motorun
kullanabildiği bir temel veri klasörü: `id1` (örneğin LibreQuake kurulumu) ya da
dağıtım paketindeki `zbase`. İkisi de varsa motor `zbase` klasörünü kullanır.
Örnek oyun temel verinin yerini almaz; QuakeC, bazı modeller ve sesler oradan gelir.
Komutları PowerShell'de çalıştır. Depo kökü, bu belgenin bulunduğu `sdk` klasörünün üstüdür.
Aşağıdaki `scripts/...` yolları, oluşturacağın oyun klasörüne göredir.

## 1. Oyun klasörünü oluştur

Depo kökünde temel komut: `py -3 tools/yeni_oyun.py benim_oyunum`.
Komut sözleşmesi `<ad> [--hedef <klasör>]`; çıktı `<hedef>/<ad>/` olur.
Araç örneğin tamamını ve iki düşmanın modellerini kopyalar; var olan klasörün üstüne yazmaz.
`--hedef` verilmezse oyun, deponun iki üst klasöründe oluşur.
Hedefi açıkça seçmek için temel komut yerine aşağıdakini kullan; yolları kurulumuna uyarla.
`$hedef`, temel veri klasörünü (`id1` ya da `zbase`) içeren dizin olmalı.

```powershell
$hedef = 'C:\Quake Zero'
$motor = 'C:\Quake Zero\zero_engine\yith.exe'
py -3 tools/yeni_oyun.py benim_oyunum --hedef "$hedef"
$oyun = Join-Path $hedef 'benim_oyunum'
```

Dosyalar: `benim_oyunum/quake.rc`, `scripts/server/main.lua`, `scripts/client/main.lua`,
`maps/oda1.bsp`, `maps/oda2.bsp`, `models/`, `sound/`; bunlar örnekten gelen başlangıçtır.
Bu adımda Lua satırı değiştirme. Düşman modellerinin kaynakları: `tools/iqm/robot.*` ve `tools/iqm/soldier/`.

Beklenen: temel veri klasörü ile `benim_oyunum` yan yana; düzenleyeceğin dosyalar oyun kopyasında.

## 2. Örneği çalıştır

Motorun temel dizinindeyken komut `yith.exe -game benim_oyunum` olur.
PowerShell'de önceki değişkenlerle herhangi bir dizinden açık yol kullanabilirsin:

```powershell
& $motor -basedir "$hedef" -game benim_oyunum
```

Dosya: `benim_oyunum/quake.rc`; mevcut `z_startmap oda1` satırını şimdilik koru.
Menüden yeni oyun aç; gerekirse konsola `map oda1` yaz. Konsolu Esc menüsünden
Options → Goto console ile açabilirsin. Kontrollerini Options menüsünden ayarla.
Konsolda `bind r "impulse 20"` yazmak R'yi şarjör doldurmaya bağlar; `1` balta, `2` tabancadır.
Beklenen: ilk odada baltayla başlarsın; ileride tabancayı alıp `2` ile seçersin, Lua HUD'u görünür.
Eksik model hatasında ilk adımı, eksik temel veri hatasında `-basedir` ve temel veri klasörünün yerini kontrol et.

## 3. Bir sayıyı değiştir, oyunda yeniden yükle

Dosya: `benim_oyunum/scripts/server/weapons_pistol.lua`.
`damage = 18` alanını `damage = 30` yap; aynı satırdaki diğer alanları koru:

```lua
  damage = 30, spread = {x = 0.01, y = 0.01}, range = 4096, kick = 2,
```

Kaydet, açık haritanın konsoluna `z_lua_reload` yaz ve tabancayla tekrar ateş et.
Beklenen: normal gövde isabetinin temel hasarı 18 yerine 30 olur; kafa çarpanı korunur.
Oyuncu ve örneğin kaydettiği durum korunur. Sözdizimi hatasında konsoldaki dosya/satırı düzelt.
Yeni model veya ses eklediğinde yeniden yükleme yetmez; `map oda1` ile haritayı yeniden aç.

## 4. Yeni bir toplanabilir ekle

Dosya: `benim_oyunum/scripts/server/pickups.lua`.
`M.definitions = {` satırının hemen altına şu girdiyi ekle:

```lua
  ammo_pistol_bonus = {kind="ammo", slot=2, amount=24, label="Bonus ammo", respawn=20,
    model="models/ammo_pistol.iqm", fallback="maps/b_shell0.bsp"},
```

`main.lua` içindeki `custom_models=false` ayarını koru: mevcut cephane modeli kullanılır.
Tanım, var olan kurulum ve kayıt/yükleme koduna otomatik katılır; yeni API gerekmez.
Dosya: `benim_oyunum/scripts/server/main.lua`; `game.map_start` içindeki
`pickups.map_start()` satırının hemen arkasına aşağıdakini ekle:

```lua
  if mapname == "oda1" then
    pickups.spawn("ammo_pistol_bonus", {x=-256, y=64, z=8})
  end
```

Konsolda `map oda1` yaz; bu yeni harita başlangıcıdır, mevcut ilerlemeni sıfırlar.
Beklenen: başlangıç koridorunda yeni kutu görünür. Tabancayı alıp `2` ile seç ve ateş et,
sonra kutuya dön: yedek cephane en fazla 24 artar, HUD'da `Bonus ammo +24` görünür.
Artık R ile şarjörü yedek cephaneden doldurabilirsin.
Yedek kapasite 96'dır; daha az boşluk varsa yalnız sığan miktar verilir, doluyken kutu kalır.
Tek oyuncuda toplanan kutu kaybolur; `respawn` süresi deathmatch içindir.

## 5. Robotu kopyalayıp yeni düşman yap

Dosya: `benim_oyunum/scripts/server/robot.lua`; aynı dizine `robot_hizli.lua` adıyla kopyala.
Yeni dosyada `monster_robot_lua` adının bütün geçişlerini `monster_robot_hizli_lua` yap.
Özellikle `M.spawn` içindeki sınıf metni ve `M.install` içindeki sınıf anahtarı değişmeli.
Yeni dosyada aşağıdaki üç sabit satırını değiştir; diğerlerini koru:

```lua
local HEALTH     = 60
local STEP       = 11
local RELOAD     = 1.0
```

`local MODEL = "models/robot.iqm"` değeri aynı kalır; yeni model üretmen gerekmez.
Dosya: `benim_oyunum/scripts/server/main.lua`. Aşağıdaki satırları belirtilen yerlere ekle:

| Mevcut satır / yer | Hemen arkasına eklenecek satır |
|---|---|
| `local robot = require("robot")` (boşluk sayısı farklı olabilir) | `local robot_hizli = require("robot_hizli")` |
| `robot.install(game.classes)` | `robot_hizli.install(game.classes)` |
| `robot.precache()` | `robot_hizli.precache()` |
| `robot.map_start()` | `robot_hizli.map_start()` |
| `robots = robot.save_state(),` | `hizli_robotlar = robot_hizli.save_state(),` |
| `robot.load_state(data.robots)` | `robot_hizli.load_state(data.hizli_robotlar)` |

`map_start` çağrısı kampanya kontrolünden önce, `load_state` çağrısı kampanya yüklemesinden önce kalmalı.
Dosya: `benim_oyunum/scripts/server/campaign.lua`; diğer `require` satırlarına şunu ekle:

```lua
local robot_hizli = require("robot_hizli")
```

Tek satırlık `M.enemies()` işlevini aşağıdakiyle değiştir:

```lua
function M.enemies() return soldier.alive() + robot.alive() + robot_hizli.alive() end
```

Beklenen: yeni sınıf yüklenir, kaydedilir ve çıkış kilidinde sayılır; eski robot da çalışır.
Henüz haritaya koymadığın için görünmez. Sonraki adımda yerleştirip davranışını sınayacaksın.
### Harita çizmeden dene: düşmanı Lua ile koy

`robot_hizli.lua` içindeki `M.precache`, haritada bu sınıftan bir düşman yoksa modeli ve sesleri hazırlamadan döner.
Düşmanı Lua ile koyacaksan o işlevdeki `if #pending == 0 then return end` satırını sil. Silmezsen `oda1`de yine çalışır
(oradaki robot aynı modeli hazırlar), ama robotsuz bir haritada oyun `setmodel (precached?): invalid` hatasıyla durur.
Sonra `benim_oyunum/scripts/server/main.lua` içinde `robot_hizli.map_start()` satırının hemen arkasına ekle:

```lua
  if mapname == "oda1" then
    robot_hizli.spawn({x=352, y=96, z=32}, 180)
  end
```

Konsolda `map oda1` yaz: hızlı robot ilk odada durur ve çıkış kilidinde sayılır. İkinci sayı baktığı yöndür (derece).
Örnek bölümlerde boş bir yer seçmek için odaların ve varlıkların koordinatlarına `tools/maps/oda/gen_oda.py` içinden bak.

## 6. TrenchBroom ile küçük bir bölüm yap ve bağla

Kurulum: `tools/maps/trenchbroom/ZeroEngine` klasörünü
`%APPDATA%\TrenchBroom\games` içine kopyala; TrenchBroom'u yeniden aç.
Preferences → Games → Zero Engine (motorun eski adı; ayar dosyasında böyle) → Game Path alanını `$hedef` ile aynı dizine ayarla.
Bu profilin varsayılan oyun alt klasörü `qzero`dur; haritanın mod aramasında
`benim_oyunum` seç. Entity tanımı olarak profildeki `zero.fgd` dosyasını kullan.
Yeni harita açarken Zero Engine ve Standard biçimini seç.

Depo kökündeki PowerShell'de kaynak klasörünü ve kendi doku kopyanı oluştur:

```powershell
New-Item -ItemType Directory -Force "$oyun/maps_src" | Out-Null
Copy-Item tools/maps/zero_test1/zero_test1.wad "$oyun/maps_src/zero_test1.wad"
```

Dosya: `benim_oyunum/maps_src/ilk_oda.map`; TrenchBroom'da bu adla kaydet.
Worldspawn özelliklerine `wad` = oyunundaki `maps_src/zero_test1.wad` dosyasının tam yolu,
`message` = `Ilk odam`, `_minlight` = `18` ekle. Doku olarak `concrete` seç.
Izgarayı 16 yap. Altı ayrı katı fırçayı aşağıdaki alt/üst köşeler arasında çiz;
ortadaki boşluk yürünecek oda, fırçalar yalnız duvar/zemin/tavandır:

| Fırça | Alt köşe (x y z) | Üst köşe (x y z) |
|---|---|---|
| Zemin | -272 -208 -16 | 272 208 0 |
| Tavan | -272 -208 192 | 272 208 208 |
| Sol duvar | -272 -208 0 | -256 208 192 |
| Sağ duvar | 256 -208 0 | 272 208 192 |
| Alt duvar | -256 -208 0 | 256 -192 192 |
| Üst duvar | -256 192 0 | 256 208 192 |

Entity Browser'dan nokta varlıkları ekle; özelliklerinde aşağıdaki satırları ayarla.
Özel sınıflar listede yok: önce `ammo_pistol` ve `monster_robot_lua` yerleştir,
ardından `classname` değerlerini tablodaki yeni adlarla değiştir. FGD'yi değiştirmek gerekmez.

| classname | origin | Diğer özellik |
|---|---|---|
| info_player_start | -192 -80 32 | angle = 0 |
| weapon_pistol | -128 -80 8 | — |
| ammo_pistol_bonus | -64 -80 8 | — |
| monster_robot_hizli_lua | 128 80 32 | angle = 180 |
| light | 0 0 144 | light = 300 |
| lua_exit | 216 0 0 | target = oda1 |

`lua_exit` bir nokta varlığıdır; Lua onun etrafında temas kutusu oluşturur.
Oyunda modeli görünmez; sağ duvarın çıkış hizasındaki yüzüne `hazard` dokusu ver.
Beklenen kaynak satırları: çıkışta `"classname" "lua_exit"` ve `"target" "oda1"`.
Var olan `oda1` çıkışı `oda2`ye gider; `oda2` çıkışının boş hedefi bitiş ekranını açar.

Derleme sırası `tools/maps/oda/build_map.cmd` ile aynıdır. O betik önce
`tools/maps/oda/gen_oda.py` çalıştırıp örnek kaynaklarını yeniden yazdığı için
kendi haritanı aşağıdaki doğrudan komutlarla derle. `$ericw` yolunu kurulumuna uyarla.
Her komut bitince `$LASTEXITCODE` değerini kontrol et; sıfır değilse sonraki satıra geçme.

```powershell
$ericw = 'C:\Qtools\tools\ericw-tools\bin'
Push-Location "$oyun/maps_src"
& "$ericw/qbsp.exe" -nopercent -leaktest -wadpath . ilk_oda.map ilk_oda.bsp
& "$ericw/vis.exe" ilk_oda.bsp
& "$ericw/light.exe" -extra4 -bounce -lit ilk_oda.bsp
Copy-Item ilk_oda.bsp,ilk_oda.lit "$oyun/maps/"
Pop-Location
```

İki uyarı zararsızdır: `info_player_deathmatch` yok ve `lua_exit` için `unmatched "target"` (hedef başka haritada).
Leak hatası varsa altı fırça arasındaki açıklığı kapat; varlıkları kapalı oda içinde tut.
WAD bulunamıyorsa worldspawn `wad` yolunu ve kaynak klasöründeki kopyayı kontrol et.
Dosya: `benim_oyunum/quake.rc`; `z_startmap oda1` yerine `z_startmap ilk_oda` yaz.
Dosya: `benim_oyunum/scripts/server/campaign.lua`; `local FIRST = "oda1"` yerine
`local FIRST = "ilk_oda"` yaz; bitiş ekranından yeniden oynama da kendi odana döner.
Beklenen: `maps/ilk_oda.bsp` ve `.lit` oluşur; rota `ilk_oda → oda1 → oda2 → bitiş` olur.

## 7. Oyna ve değişiklikleri doğrula

Dosyalar: `maps/ilk_oda.bsp`, `quake.rc` ve düzenlediğin sunucu betikleri.
Bu adımda yeni satır ekleme. Motoru kapatıp 2. adımdaki komutla yeniden aç;
yeni oyun artık ilk odanı açmalı. Açık oturumda doğrudan denemek için `map ilk_oda` yaz.

1. Tabancayı alıp `2` ile seç, ateş et; bonus kutusunu al, yedek cephaneyi kontrol et ve R ile doldur.
2. Robot hayattayken işaretli çıkışa dokun: kilitli kalmalı, HUD bir düşman saymalı.
3. Hızlı robotun uyarısında yana kaç. 60 canı, 30 temel hasarlı iki gövde isabetiyle bitmeli.
4. Robot ölünce HUD çıkışa yönlendirmeli. Çıkışa yürü: `oda1`, onun ardından `oda2` açılmalı.
5. Son bölümde tüm düşmanları bitirip çıkışa dokun: bitiş ekranı; bir saniye sonra ateşle yeniden başla.
6. Ayrı denemede robot canlıyken `save ilk_deneme`, sonra `load ilk_deneme` yaz.
   Robot, toplanabilirlerin durumu ve kilit geri gelmeli; `z_lua_reload` de bunları korumalı.

Beklenen: yeni oyun, bölüm geçişi, bitişten dönüş ve kayıt/yükleme aynı kurallarla çalışır.

Elle oynamak istemediğinde motor bir tuş listesini kendisi oynar. Dosya: `benim_oyunum/deneme.txt`:

```text
map oda1
ingame oda1
wait 30
+forward
wait 35
quit
```

```powershell
& $motor -basedir "$hedef" -game benim_oyunum -window -nosplash -condebug +z_script deneme.txt
```

`ingame` harita açılıp oyuncu doğana kadar, `wait` verilen kare sayısı kadar bekler (bir kare 0,02 saniye oyun süresi).
`ingame` satırından sonra ilk girdiden önce kısa bir `wait` bırak: oyuncu yeni doğmuştur. Diğer satırlar konsol komutudur.
Konsol çıktısı, komutu çalıştırdığın klasördeki `qconsole.log` dosyasına yazılır. Daha uzun örnek: `tools/oyun/kosu1.txt`.
Depodaki `kapi.cmd` motoru ve örnek oyunu sınar; senin oyununu açmaz, yeşil olması oyununun çalıştığını göstermez.
MSYS2 derleyicisi, LibreQuake ve özgün oyun verisi ister (yollar `tools/kapi.py` başında); kısıtlı bir korumalı alanda koşmaz.
Lua hatasında konsolun gösterdiği dosyayı düzelt; yeni varlık/model eklediysen haritayı yeniden aç.
Bu belgenin API/yol denetimi depo kökünde: `py -3 tools/kilavuz_check.py` → `0 sorun`.
