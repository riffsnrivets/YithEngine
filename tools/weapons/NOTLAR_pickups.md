# Görev Y — Lua silah ve cephane alımları

18 Ekim 2026. Temel: kendi W teslimim + kullanıcının belirttiği **zero_src_063.zip**
(görev metnindeki 062 yerine 063) + `LUA_SERVER_API.md` dosyasının 0.6.3 bölümü.
Claude'un tabanca düzeltmesi esas alındı: **kick = +2**, pozitif namlu yukarı.
Yalnız `team/Y_codex/` içine yazıldı. Motor kaynakları, W teslimi ve harita
değiştirilmedi; motor exe'si çalıştırılmadı. Valve/Half-Life kodu kullanılmadı.

## Teslim

`scripts/` ağacı örnek Lua oyununa uygulanacak tam teslimdir:

- `server/pickups.lua`: tek tanım tablosu, sınıflar, klasik eşleme, touch,
  görsel hareket, alma ve yeniden doğma, kayıt/yükleme.
- `server/weapons.lua`: sahiplik, verme API'leri, yedek sınırı, spawn sıfırlaması,
  sahip olunan silahlar arasında seçim, sürümlü kayıt. W'nin FSM'si korunur.
- `server/weapons/pistol.lua`: 12/24 başlangıç, 96 yedek sınırı, tekrar silah
  alınca 12 yedek; doğru geri tepme işareti. Balta tanımı W ile aynı.
- `server/weapons_pistol.lua`, `weapons_axe.lua`: alt klasördeki tanımların birebir
  düz kopyaları. Yükleyici `[a-z0-9_]`, en fazla 32 karakter istediğinden bu adlar
  require edilir. `run_tests.cmd` her çalışmada kopyaları yeniler.
- `server/main.lua`: mevcut jeton/asker kurallarına pickup sınıfları, precache,
  map_start, save/load ve player_spawn bağları eklenir.
- `client/main.lua`: sağ altta cephane korunur, sol altta 1,5 saniyelik alım mesajı.
  Mesaj jetonsuz haritada da çizilir; init/shutdown temizler.
- `test_pickups.lua`, güncellenmiş `test_weapons.lua`, `lua_test_runner.c`,
  `run_tests.cmd`: motoru başlatmadan bağımsız Lua 5.4.7 doğrulaması.
- `reference/`: 063 zip'inin değiştirilmemiş açılımı. `build/`: test aracı,
  derleme nesneleri ve günlükler; oyuna kopyalanmaz.

## Sayılar

| Parametre / sınıf | Davranış |
|---|---|
| Başlangıç | Balta + tabanca, tabanca 12 şarjör / 24 yedek |
| Tabanca en fazla yedek | 96; şarjör ayrı olarak en fazla 12 |
| `weapon_pistol` | Yeni sahiplikte dolu 12'lik şarjör; mevcut sahiplikte +12 yedek |
| `weapon_axe` | Yeni sahiplik; zaten varsa cephanesi olmadığından alınmaz |
| `ammo_pistol` | En fazla +12 yedek |
| `ammo_pistol_big` | En fazla +36 yedek |
| Silah yeniden doğma | Deathmatch'te 30 saniye |
| Cephane yeniden doğma | Deathmatch'te 20 saniye |
| Tek oyunculu | Başarılı alımda nesne tamamen kaldırılır |
| Görsel hareket | 90 derece/s dönüş; temel z etrafında ±2 birim, sin(2t) |
| Think / trigger | 0,05 s; kutu (-16,-16,0)..(16,16,32) |
| Alım sesi | `weapons/pkup.wav`, kanal 3, ses 1, zayıflama 1 |
| Alım mesajı | `pickup` net anahtarı, 1,5 saniye |

Sadece `classname=player`, health > 0 ve geçerli oyuncu slotu olan nesne alır.
Yedek doluysa cephane veya mevcut silah tüketilmez. Kısmi boşlukta yalnız sığan
miktar alınır; örneğin yedek 72 iken büyük kutu +24 verir ve kaybolur. Mevcut
silah şarjörü doğrudan doldurulmaz. Yeni silah otomatik seçilmez; oyuncu impulse
ile seçer. Silaha sahip olmadan cephane biriktirmek mümkündür.

## Klasik sınıf eşleme tablosu

| Harita sınıfı | Lua karşılığı | Mevcut tabanca sahibine verilen |
|---|---|---|
| `weapon_shotgun` | `weapon_pistol` | +12 yedek |
| `weapon_supershotgun` | `weapon_pistol` | +12 yedek |
| `weapon_nailgun` | `weapon_pistol` | +12 yedek |
| `weapon_supernailgun` | `weapon_pistol` | +12 yedek |
| `weapon_grenadelauncher` | `weapon_pistol` | +12 yedek |
| `weapon_rocketlauncher` | `weapon_pistol` | +12 yedek |
| `weapon_lightning` | `weapon_pistol` | +12 yedek |
| `item_shells` | `ammo_pistol` | +12 yedek |
| `item_spikes` | `ammo_pistol` | +12 yedek |
| `item_rockets` | `ammo_pistol` | +12 yedek |
| `item_cells` | `ammo_pistol` | +12 yedek |

Oran: ilk prototipte her klasik eşya bir tabanca şarjörüne çevrilir. Eski bir
roket/çivi kutusunun adedini .45 mermisi saymak yerine haritadaki yerleşim sıklığı
esas alınır; bol çivili haritalarda tek kutuyla 96 yedeğin dolması önlenir.
Bu son oyun dengesi değildir. Büyük Lua kutusu açıkça 36 verir. Eski kutuların
spawnflags ile büyük/küçük ayrımı yapılmaz: mevcut engine.get spawnflags vermiyor.

`main.lua` başındaki `pickups.install(game.classes, {legacy=true, ...})` içinde
legacy=false seçmek klasik eşlemeleri kayıt öncesinde kapatır; dört yeni sınıf
çalışmayı sürdürür. Sağlık/zırh/anahtar sınıfları hiç kaydedilmez ve QC'ye kalır.
Yeni bir **zaten kayıtlı silahın** yerdeki sınıfı için definitions tablosuna tek
satır eklemek yeterlidir; yeni sınıf otomatik kurulur. Silahın kendi davranışı
ayrıca weapons kayıt tablosunda tanımlanır.

## Modeller ve yedek seçimi

| Sınıf | Özel model | Dağıtılan varsayılan yedek |
|---|---|---|
| `weapon_pistol` | `models/w_pistol.iqm` | `progs/g_shot.mdl` |
| `weapon_axe` | `models/w_axe.iqm` | `progs/g_shot.mdl` |
| `ammo_pistol` | `models/ammo_pistol.iqm` | `maps/b_shell0.bsp` |
| `ammo_pistol_big` | `models/ammo_pistol_big.iqm` | `maps/b_shell1.bsp` |

Özel modeller bu görevde üretilmedi. `custom_models=false` varsayılanıyla temel
Quake varlıklarındaki yedekler kullanılır; balta yedeğinin görüntüsü de geçici
shotgun'dır. Kendi model paketi hazırsa aynı install çağrısında true seçilir.
Yedek kaynaklar da oyun/base paketiyle sağlanmalıdır; zip varlık paketi değildir.

**Otomatik dosya yoklama yapılmaz:** mevcut precache_model eksik modelde
`Mod_ForName(..., true)` üzerinden motor hatası verir; pcall ile güvenli bir
dosya varlığı sorgusuna dönüştürülemez. IO'suz API'de dosya sorgusu olmadığından
olmayan IQM'yi deneyip oyunu kapatmak yerine yedekler önceden seçildi. Yeni motor
API'si uydurulmadı. Custom=true, tüm özel modellerin sağlandığını ifade eder.

## Verme API'si ve kayıt

```lua
weapons.has(player, slot)                  -- boolean
weapons.give_weapon(player, slot)          -- yeni_sahiplik, verilen_mermi
weapons.give_ammo(player, slot, n)          -- gerçekten alınan miktar
weapons.player_spawn(player)               -- deathmatch sıfırlaması / SP join
```

`give_weapon` mevcut silah için false ve verilen yedek miktarını döndürür; yeni
silah için true ve eklenen şarjör miktarını döndürür. Kimlikler geçerli oyuncu
olmalıdır; pickup modülü bunu önceden doğrular. Cephane miktarı sonlu ve negatif
olmamalıdır; tam sayıya aşağı yuvarlanır. Yedek kapasitesi silah tanımındaki
max_reserve'den gelir.

Weapons kaydı sürüm 2'dir; sahiplik ve W'den gelen bütün timer/salınım alanları
saklanır. W sürüm 1 yüklenir: eskiden kayıtlı envanter slotları sahip kabul edilir.
Kayıt/yükleme oyuncu slotuyla yapılır; entity kimliklerinin aynı olması gerekmez.

Pickup kaydı sürüm 1'dir: yalnız kalan aktif/gizli nesneler, temel konum, dönüş
açısı, animasyon fazı ve yeniden doğmaya **kalan saniye** tutulur. Tek oyunculuda
alınmış nesne listede bulunmaz; load harita sınıflarını yeniden çoğaltmaz.
Deathmatch nesnesi görünmez ve SOLID_NOT olur, tek timer ile yeniden açılır.
Load mevcut tracked/pending Lua nesnelerini temizleyip kayıttakileri yeni id'lerle
kurar. Motorun host_cmd.c'de Lua nesnelerini .sav'den çıkarmasıyla uyumludur.

Tek oyunculuda ölümde seviye yeniden yüklenmesi motor/QuakeC'nin sorumluluğudur;
player_spawn mevcut kayıt envanterini silmez. Deathmatch'te player_spawn her
doğuşta FSM, bekleyen vuruş ve envanteri sıfırlar; 12/24 + balta/tabanca kurar.

## Claude'dan beklenen motor eklemeleri — üç gerekli nokta

1. **`engine.cvar("deathmatch") -> number`**: sunucu tarafında salt okuma.
   Verilen 063 zip'inde kayıtlı değil. Boolean değil sayı beklenir, 0 tek oyunculu.
2. **`game.player_spawn(player)`**: QC PutClientInServer sonrası, her gerçek
   yeniden doğuşta çağrılmalı; yalnız ilk bağlantıdaki player_join yeterli değil.
   Save yüklenirken eski envanteri silen sahte bir respawn olayı üretilmemeli.
   Verilen 063 kaynakta bu kanca henüz çağrılmıyor.
3. **`game.classes[classname]` için QuakeC'den önce sahiplenme önceliği**:
   `Quake/pr_edict.c` mevcut 063'te `if (!func && ZeroLua_ClaimSpawn(...))`
   kullanıyor. Dolayısıyla bilinen `weapon_supershotgun`, `item_spikes` vb.
   Lua'ya ulaşmaz. Bu şart kayıtlı Lua sınıfını önce deneyecek biçimde motor
   tarafında düzenlenmeli; kayıtlı olmayan sınıflar normal QC yoluna devam etmeli.
   Sınıf callback'i false dönünce sahipliği geri vermiyor; bu yüzden devre dışı
   eşlemeler baştan classes tablosuna hiç eklenmiyor.

Bu üç nokta tamamlanmadan klasik harita eşlemesinin gerçek 063 motorda çalıştığı
iddia edilmez. İsimler değiştirilmedi, C düzeltmesi teslim içine gizlenmedi.

063'e uyum için Lua tarafında iki ayrıntı da ele alındı:

- `game.player_input` true dönmezse impulse QC'ye gidiyor. main artık silah
  seçimlerini 1–8, 10/12 ve reload 20'yi tüketir; tanımlanmış slot 9 varsa onu da
  tüketir. Varsayılan impulse 9/255 hileleri QC'ye bırakılır. Sahip olunmayan
  veya tanımlanmayan normal bir silah slotu QC üzerinden seçilemez.
- `net_set` aynı anahtar/değeri tekrar göndermiyor. Başarılı her alımda önce boş
  pickup, sonra etiket gönderilerek aynı kutudan sonraki mesaj da tetiklenir.
  İstemci zamanı 1,5 saniyeyi ölçer. Yeniden bağlanmada motor son net değerlerini
  tekrar gönderdiğinden son alım mesajı bir kez yeniden görünebilir; pickup anahtarı
  kalıcı bir envanter verisi olarak kullanılmaz.

## Testler ve sınırlar

`run_tests.cmd`: MSVC 19.44 ile zip içindeki Lua 5.4.7'den bağımsız test yürütücüsü
derler. Motor exe'si/oyun haritası çalıştırılmaz, yeni derleyici indirilmez.
Runner io/os/debug/package/load/loadfile/dofile/string.dump sunmaz; require adları
motor kuralıyla sınırlıdır. Lua kota/bellek limitleri bu hostta emüle edilmez.

**Sonuç: 1.794 silah + 316 pickup kontrolü = 2.110 başarılı, 0 hata.**
Günlükler: `build/test_results.txt`, `build/pickup_results.txt`, `build/compile.log`.

Kapsam: alma, kısmi/dolu yedek, mevcut/yeni silah, sahip olunmayan slota geçmeme,
tek satırla yeni pickup tanımı, ölü/NPC/geçersiz oyuncu reddi, 11 klasik eşleme,
eşlemeyi kapatma, zero_test1'in dört ilgili sınıfı, bob/dönüş, DM 20/30 saniye
sınırları, gizli nesneye tekrarlı dokunma/iki oyuncu yarışı, aynı alım mesajı,
SP alınan eşyanın dönmemesi, DM kalan timer ve yeni id ile yükleme, envanter
v1/v2 ve respawn, gerçek main map_start/save/load bağlantısı, HUD süre/konum.
Sahte engine QC oyuncularına yazmayı reddeder ve net_set tekilleştirmesini taklit eder.

W'nin yarı otomatik, animasyon sırası, gecikmeli balta ve aynı karede 8/10/14 ms
komut testleri de yeniden geçti. Cephane beklentileri 24 yedeğe, kick +2'ye ve
save sürümü 2'ye güncellendi. Jeton/asker modülleri değiştirilmedi.

Gerçek model varlığı, görsel kabul, çarpışma/trigger dünyası ve yukarıdaki üç
motor bağlantısı bağımsız Lua testlerinin kapsamı dışındadır. zero_test1.map
değiştirilmedi; gerçek harita kabulü motor entegrasyonundan sonra yapılmalıdır.
