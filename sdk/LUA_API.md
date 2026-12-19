# Zero Engine — Lua API

## Giriş

Bu belge mevcut `Quake/zero_game_lua.c` içindeki `zl_engine_funcs` ve
`Quake/zero_cl_lua.c` içindeki `zc_funcs` kayıtlarını ve çağrı noktalarını anlatır.
Alt düzey sınırlar `zero_gameapi.c`, fizik davranışı `zero_phys_sv.c` kaynaklarından alınmıştır.
Sunucu ve istemci ayrı Lua 5.4.7 bağlamlarıdır; aynı adlı `engine` tabloları farklı işlevler içerir.

- Sunucu: `<oyun>/scripts/server/main.lua`. Yoksa yalnız QuakeC çalışır.
  Dosya oyun tablosunu döndürür; döndürmezse global `game` tablosu aranır.
- İstemci: `<oyun>/scripts/client/main.lua`. Yoksa özel HUD çalışmaz.
  Dosyanın oyun tablosunu döndürmesi zorunludur; global tablo alternatifi yoktur.
- `require("coins")`, bulunduğu bağlama göre `scripts/server/coins.lua` veya
  `scripts/client/coins.lua` yükler. Modül adı 1–32 bayt, yalnız `a-z`, `0-9`, `_`;
  alt dizin, nokta ve büyük harf kabul edilmez. Dosyalar motorun oyun dosyası aramasından
  okunur. Sonuç bağlam içinde önbelleklenir; `nil` sonuç `true` yapılır.
  Eksik dosya, geçersiz ad ve derleme hatası Lua hatasıdır. Yalnız metin kabul edilir.
- Temel kitaplık, `coroutine`, `table`, `string`, `math`, `utf8` açıktır.
  `io`, `os`, `debug`, `package`, `load`, `loadfile`, `dofile`, `collectgarbage`,
  `string.dump`, `math.randomseed` yoktur. `print(...)` konsola yazar.
- `math.random()`, `math.random(m)`, `math.random(m,n)` motorun sunucu oyun akışı 0'ını
  kullanır: sırasıyla `[0,1)`, `1..m`, `m..n`; boş aralık hatadır. Aynı değiştirme
  istemci kum havuzunda da vardır; istemciye özel bağımsız bir rastgele akış sunulmaz.

| Sınır | Sunucu | İstemci |
|---|---|---|
| Lua komut kotası | `z_lua_quota`, varsayılan 100000; sunucu karesi başında yenilenir | `z_lua_cl_quota`, varsayılan 50000; her draw, net ve shutdown çağrısı öncesinde yenilenir |
| Lua belleği | `z_lua_mem`, varsayılan 8 MiB, 1–256 aralığına sıkıştırılır | `z_lua_cl_mem`, varsayılan 4 MiB, 1–64 aralığına sıkıştırılır |
| İlk yükleme | Normal kotanın 10 katı | Normal kotanın 10 katı; init bu bütçeyi paylaşır |
| Yakalanmamış hata / kota veya bellek aşımı | Bağlam durur, harita `Host_Error` ile kapanır | Bağlam kapanır, neden konsola yazılır; oyun sürer |

Komut kotası 1000 Lua komutluk adımlarla ölçülür; en az bir adım vardır ve eşik
aşıldığında hata oluşur. Coroutine'ler aynı bütçeyi paylaşır. `pcall` kota/bellek
aşımını yakalasa bile durma nedeni silinmez. Bellek tavanı bağlam açılırken alınır.
Kayıt ve yükleme sırasında ayrıca kota yenilemeleri vardır; aşağıda açıklanmıştır.

Tanılama konsol komutları: `z_lua`, `z_lua_cl` (durum, bellek, çağrı süreleri),
`z_lua_selftest` (12 kum havuzu testi), `z_gameapi`, `z_gameapi_selftest`.

`z_lua_reload`, düzenlenen betikleri harita açıkken yeniden yükler. Önce bütün sunucu betiklerinin
derlendiğine bakar; derlenmeyen varsa eskiler çalışmayı sürdürür. Sonra kayıt alıp yüklemekle aynı yolu
izler: `game.save()`, Lua varlıklarının silinmesi, yeni bağlam, `game.load(veri)`; istemci betiği de yeniden
açılır. Oyuncular, QC varlıkları ve `engine.persisted()` değişmez. Precache çalışmaz: yeni bir model veya
ses için haritayı yeniden açın. Save kancası yoksa harita `restart` ile baştan başlar.

`z_startmap` (varsayılan `start`), menüdeki yeni oyunun ve haritasız açılan sunucunun ilk haritasıdır.
`z_script <dosya>`, oyun klasöründeki metni satır satır, sabit kare süresi ve sabit rastgelelikle oynatır:
`wait <kare>`, `ingame [harita]` (oyuncu doğana kadar bekler; 1000 karede olmazsa oyun kapanır),
`key <tuş>`, diğer satırlar konsol komutudur. Oynarken gerçek tuşlar yok sayılır.

## Sunucu işlevleri

İmzalarda `=değer` isteğe bağlı argümanın varsayılanını, `→ yok` Lua dönüş değeri
olmadığını belirtir. `id` motorun tamsayı varlık kimliğidir, edict sırası veya oyuncu
slotu değildir; silme/yükleme sonrasında geçerliliğini yitirebilir. `p` oyuncu kimliğidir.
Vektör girdisi `{x=1,y=2,z=3}` veya `{1,2,3}`; adlandırılmış bileşen varsa önceliklidir.
Üç bileşen de sayı olmalıdır. Dönen vektörler `{x=…,y=…,z=…}` biçimindedir.

Tablolardaki **sahiplik** koşulu, varlığın canlı ve bu Lua bağlamına ait olmasını
zorunlu tutar; aksi Lua hatasıdır. Diğer işlevler için belirtilen `nil`/`false`
durumları dışında yanlış argüman türü veya motorun `invalid`, `denied`, `limit`,
`unsupported` sonucu Lua hatasına dönüşür. Tüm işlevler ortak bağlam kotalarına tabidir.

### Genel, varlık ve sorgu

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.log(...) → yok` | Değerleri metne çevirip aralarına boşluk, sonuna satır sonu koyarak konsola yazar. |
| `engine.time() → sayı` | Sunucu oyun zamanı, saniye. |
| `engine.random() → sayı` | Kayıtla saklanan, haritada tohumlanan oyun akışı 0'dan `[0,1)`; davranış izi kaydında tekrarlanabilir akış. |
| `engine.cvar(ad) → sayı, metin` | Salt okunur konsol değişkeni. Yoksa yalnız `nil`; adında büyük/küçük harf duyarsız `password` veya `rcon` geçiyorsa hata. |
| `engine.players() → tablo` | Aktif ve oyuna doğmuş oyuncu kimliklerinin 1 tabanlı dizisi; yoksa boş tablo. |
| `engine.player(slot) → id veya nil` | `1..maxclients` slotunu kimliğe çevirir; aralık dışı `nil`. Aktif/doğmuş oyuncu kontrolü yapmaz. |
| `engine.slot(id) → slot veya nil` | Geçerli oyuncu kimliğini `1..maxclients` slotuna çevirir; geçersiz veya oyuncu olmayan kimlikte `nil`. |
| `engine.spawn(sınıf) → id` | Yeni varlığı Lua sahiplenir, classname yazar; sınıf kancasını kendiliğinden çağırmaz. Harita/edict sistemi hazır olmalı; varlık havuzu doluysa hata. Sınıf metni en çok 255 bayt ve aşağıdaki ortak metin havuzuna tabidir. |
| `engine.remove(id) → yok` | Sahiplik gerekir; olay işleyicilerini ve varlığı siler. Dünya ve oyuncu slotları silinemez. |
| `engine.owned(id) → bool` | Canlı varlık bu bağlama ait mi? Eski/silinmiş kimlikte `false`. |
| `engine.get(id) → tablo veya nil` | Her sahibin varlığını okuyabilir; geçersiz/silinmiş kimlikte `nil`. Aşağıdaki alanların anlık kopyasını döndürür. |
| `engine.set(id, alanlar) → yok` | Sahiplik gerekir. Aşağıdaki yazılabilir alanları günceller, varlığı dünyaya yeniden bağlar. Tanınmayan alanları yok sayar. |
| `engine.player_set(p, alanlar) → bool` | Canlı bir oyuncunun `health` (1–999), `armor` (0–999), `armor_type` (0–1, emilen hasar oranı), `origin`, `angles`, `velocity` alanlarını yazar; verilmeyen alan değişmez. Önce hepsi denetlenir: oyuncu değilse, ölüyse, sayı sınır dışında veya sonsuzsa hata. Yeni origin katı bir şeyin içindeyse `false` döner ve hiçbir alan yazılmaz. Zırh verilip türü 0 kalırsa 0.3 yapılır. Öldürmek için `engine.damage` kullanın. |
| `engine.changelevel(harita) → bool` | Sıradaki haritaya geçer; geçiş sunucu karesinin dışında yapılır, çağrıdan sonra betik sürer. Ad yalnız harf, rakam, `_`, `-`, en çok 48 bayt; harita yoksa hata. Geçiş zaten istenmişse veya bir kayıt yükleniyorsa `false`. `game.map_end` içinde hata. |
| `engine.persisted() → düz veri veya nil` | Önceki bölümün `game.persist` dönüşünün yeni bir kopyası; bölümler arası taşınan veri yoksa `nil`. Bkz. [Bölümler arası veri](#bölümler-arası-veri). |
| `engine.setmodel(id, ad) → yok` | Sahiplik ve önceden precache edilmiş model gerekir. Modeli ve model sınırlarından mins/maxs değerlerini ayarlar; ardından özel boyut için setsize çağrılabilir. |
| `engine.setsize(id, mins, maxs) → yok` | Sahiplik gerekir; çarpışma kutusunu ayarlar. Her eksende mins ≤ maxs olmalı, NaN olamaz; aksi hata. |
| `engine.find(sınıf, sonraki=0) → id veya nil` | Classname eşleşmesi; 0 baştan, başka kimlik onun sonraki slotundan arar. Bittiğinde `nil`; sıfır olmayan geçersiz kimlik hata. |
| `engine.trace(baş, son, yoksay=0, tür=0) → tablo` | Noktasal iz. Tür: 0 normal, 1 canavarları yok say, 2 füze izi. Harita ve sıfır olmayan yoksay kimliği geçerli olmalı. Sonuç `{fraction,endpos,normal,startsolid,ent}`; ent yoksa alan bulunmaz. Dünya kimliği dönebilir. `allsolid`, `inwater`, `inopen` Lua'ya verilmez. |

`get` alanları: `id`; vektörler `origin`, `angles`, `velocity`, `mins`, `maxs`;
sayılar `health`, `frame`, `skin`, `effects`, `solid`, `movetype`, `flags`;
metinler `classname`, `targetname`, `target`, `model`, `netname`, `message`.
Oyuncularda ayrıca `armor` ve `armor_type` bulunur.
Metin okumaları 255 bayta kesilebilir; `modelindex` döndürülmez.

`set` yalnız `origin`, `angles`, `velocity`, `health`, `frame`, `skin`, `effects`,
`solid`, `movetype`, `flags`, `targetname`, `target` yazar. Sayısal/vektör alanlarda
`nil` değişiklik yapmaz; son üç sayısal alan tamsayıya çevrilir. Hedef metinleri yalnız
string türündeyse yazılır. `spawn` classname'i ve bu iki hedef alanı en çok 255 bayttır;
oturum boyunca ortak 512 farklı metinlik havuz kullanılır, aynı metin tekrar yer kaplamaz.

Sunucuda tanımlanan sabitlerin tam listesi:
`engine.SOLID_NOT`, `engine.SOLID_TRIGGER`, `engine.SOLID_BBOX`, `engine.SOLID_BSP`,
`engine.MOVETYPE_NONE`, `engine.MOVETYPE_PUSH`, `engine.MOVETYPE_TOSS`,
`engine.MOVETYPE_FLY`, `engine.MOVETYPE_NOCLIP`, `engine.EF_DIMLIGHT`,
`engine.EF_BRIGHTLIGHT`. Diğer Quake sabitleri otomatik sunulmaz.

### Zamanlama ve varlık olayları

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.think(id, gecikme, fn) → yok` | Sahiplik gerekir. Saniye cinsinden gecikme en az 0.001 yapılır; tek nextthink zamanı ve işleyicisi atanır. Tekrarlamak için fn yeniden planlamalıdır. `fn(self, other)` çağrılır; normal think olayında other `nil` olur. fn zorunlu işlevdir. |
| `engine.on(id, olay, fn) → yok` | Sahiplik gerekir. Olay yalnız `touch`, `blocked`, `damage`, `die`, `use`; başka ad hata. fn işlev veya kaldırmak için açıkça `nil`; olay başına önceki işleyicinin yerini alır. |

Olay imzaları (oyun tablosu kancaları değil, `on` geri çağrıları):

| Geri çağrı | Ne zaman / argümanlar |
|---|---|
| `touch(self, other)` | Temas; other karşı varlık kimliği, motor olayında yoksa `nil`. |
| `blocked(self, other)` | Hareketin engellenmesi; other engelleyen varlık. |
| `damage(self, saldıran, miktar, hit)` | QuakeC `th_pain` çağrısı; miktar QC'nin gönderdiği hasar. |
| `die(self, saldıran, hit)` | QuakeC `th_die` çağrısı; saldıran `damage_attacker`, yoksa dünya. |
| `use(self, kullanan)` | QuakeC use çağrısı; kullanan `activator`, yoksa QC `other`. |

Hasar olaylarının `hit` tablosu `{group,part,point,dir}`: hitbox grubu, kemik adı,
dünya vuruş noktası ve yön vektörü. Grup bilinmiyorsa 0, kemik adı boş metindir.
Önce gecikme telafili vuruş, sonra güncel iskelet pozu kullanılır; doğrudan iz yoksa
saldırandan gövde merkezine yön hesaplanır. Soldier örneğinde gruplar 1 kafa,
2 göğüs, 3 karın, 4/5 kollar, 6/7 bacaklardır; bu tüm modellere ait sabit bir şema değildir.

### Medya ve HUD'a veri gönderme

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.precache_model(ad) → yok` | Yalnız harita yüklenirken: sınıf spawn'ı, precache ve yeni harita map_start aşamaları (zaten listede olan ad her zaman kabul edilir). Ad boş olamaz, ilk baytı boşluk/kontrol karakteri olamaz, `..` içeremez, 64 bayttan kısa olmalıdır. Ortak model tablosu 4096 yuva; doluluk hata. Aynı ad tekrar eklenmez. Model yüklenememesi motor hatası olabilir. |
| `engine.precache_sound(ad) → yok` | Aynı yükleme ve yol kuralları; ses tablosu 2048 yuva. Yol `sound/` köküne göredir, ör. `misc/talk.wav`. |
| `engine.sound(id, kanal=0, ad, ses=1, zayıflama=1) → yok` | Canlı varlık merkezinden, sahiplik gerekmeden ses. Kanal 0–7; 0 otomatik, 1–7 aynı varlık/kanalın sesini keser. Ad precache edilmiş olmalı; ses 0–1, zayıflama 0–4, aksi hata. Ad üçüncü argüman olduğu için varsayılan kanal kullanırken `nil` verilebilir. |
| `engine.sound_at(konum, ad, ses=1, zayıflama=1) → yok` | Dünya noktasından ses; başka sesi kesmez. Konum sonlu sayılardan oluşmalı; precache, ses ve zayıflama koşulları sound ile aynı. |
| `engine.centerprint(p, metin) → yok` | Aktif oyuncunun ekran merkezine metin; geçersiz, oyuncu olmayan veya aktif olmayan hedef hata. |
| `engine.effect(tür, konum) → yok` | `gunshot`, `blood`, `spark`, `explosion` geçerli; diğer adlar hata. Geçici efekt/kan parçacığı üretir, tek başına hasar vermez. |
| `engine.muzzleflash(id) → yok` | Sahiplik gerekir; varlığın namlu ışığı efekt bitini açar. |
| `engine.net_set(p_veya_0, anahtar, değer) → yok` | 0 herkese, p oyuncu kimliğine gönderir (slot değildir). Değer Lua metnine çevrilir. Anahtar 1–24 bayt ve yalnız `a-z0-9_`; değer en çok 128 bayt, çift tırnak/CR/LF içeremez. Hatalı hedef veya sınır aşımı hata. Herkese ait 64, her oyuncuya ayrı 64 anahtar saklanır. Aynı değer yeniden gönderilmez; silme işlemi yoktur, `nil` metne çevrilir. |

Net değerleri yalnız Zero betik desteğini bildiren istemcilere güvenilir kanaldan
gider; destek bildirimi/yeniden bağlanma sırasında önbellek tekrar yollanır.
Harita başında sunucu önbelleği sıfırlanır; `.zls` onu otomatik saklamaz.
Kayıt yüklerken gerekli değerleri `game.load` içinde tekrar yayımlayın.
Ortak ve oyuncuya özel anahtarlar istemcide tek tabloya yazılır; aynı adı iki alanda
kullanırsanız son gelen kazanır, kalıcı bir öncelik kuralı yoktur.

Örnekteki jeton bildirimi:

```lua
engine.net_set(player, "tokens", score[player] or 0)
engine.sound(player, 0, "misc/talk.wav", 1, 1)
```

Bir noktadan gelen sesi yakındaki karaktere bağlamayın: tuş, kablo ve alarm için
gerçek kaynak veya `sound_at` kullanın. WAV sesler 8/16 bit, mono/stereo olabilir;
stereo yüklenirken monoya indirilir. Motor sesleri karıştırma hızına (varsayılan 44.1 kHz) pencereli sinc ile
çevirir; eski düşük frekanslı çıkış için `sndspeed 11025` bulunur.

### Yaratık, hareket ve hasar

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.seq(id, ad_veya_indeks) → indeks` | Sahiplik gerekir; iskelet sekansını seçer. Aynı sekansın saatini sıfırlamaz. Modelde sekans yoksa/geçersizse hata. |
| `engine.seq_info(id) → tablo veya nil` | Canlı varlık gerekir; sahiplik aranmaz. Sekans bilgisi yoksa `nil`, varsa `{name,index,time,duration,done}`; süreler saniye. |
| `engine.walkmove(id, yaw, mesafe) → bool` | Sahiplik gerekir. Yaw derece; yatay Quake canavar yürüyüşü, basamak çıkar ve kenardan düşmeyi önler. Movetype STEP yapılır. Yerde/uçuyor/yüzüyor değilse veya adım başarısızsa `false`; tetikleyicilere dokunabilir. |
| `engine.droptofloor(id) → bool` | Sahiplik gerekir; kutuyu 256 birim aşağı izler. Zemin bulunmazsa veya tamamen katı içindeyse `false`; başarılıysa yere taşır, zemin bayrağını/varlığını atar, NONE hareketini STEP yapar. |
| `engine.takedamage(id, can=50) → yok` | Sahiplik gerekir. Can > 0: health ve DAMAGE_AIM ayarlar, pain/die yönlendirmesini kurar; NOT/TRIGGER katılığını SLIDEBOX yapar. Can ≤ 0 yalnız hasar almayı kapatır. FL_MONSTER eklemez. |
| `engine.damage(hedef, saldıran, miktar) → yok` | Her iki kimlik canlı olmalı; sahiplik aranmaz. Hedef hasar almıyorsa veya miktar > 0 değilse işlem yok. QC T_Damage üzerinden hasar; bu işlev yoksa yalnız health azaltılır. |
| `engine.can_see(id, hedef) → bool` | İki canlı varlığın gözleri arasında canavarları yok sayan noktasal görüş izi; engelsiz ve başlangıç katı dışında ise true. Göz için `eyes` bağlantısı, yoksa origin ve view_ofs.z veya maxs.z−6 kullanılır. |
| `engine.attachment(id, ad) → vektör veya nil` | Canlı varlık gerekir; sunucu iskelet pozundaki adlandırılmış bağlantının dünya konumu. Model/bağlantı bulunmazsa `nil`. |

### Oyuncu silahları

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.claim_weapons(açık) → yok` | Lua doğruluk değerine göre tüm oyuncuların silah denetimini açar/kapatır; varsayılan kapalıdır. Yeni Lua bağlamında yeniden ayarlanmalıdır. |
| `engine.aim(p) → tablo` | `{origin,forward,right,up}`; origin göz konumu, yönler v_angle'dan. Canlı kimlik gerekir; uygulama oyuncu slotu kontrolü yapmaz. |
| `engine.view_kick(p, derece) → yok` | Punch pitch'ten derece çıkarır; pozitif değer namluyu yukarı iter. Canlı kimlik gerekir, sahiplik/slot kontrolü yok. |
| `engine.viewmodel(p, model) → yok` | Oyuncu slotu ve precache edilmiş model gerekir; `""` modeli kaldırır. Model değişince sekans 0, başlangıç zamanı şimdi, süre 0 yapılır. Ağdaki uygulaması claim_weapons açıkken olur. |
| `engine.viewanim(p, ad_veya_indeks, baştan=false) → indeks veya nil` | Önceden boş olmayan viewmodel ayarlanmış olmalı, aksi hata. Ad büyük/küçük harf duyarsız aranır; indeks 0–127 ve varsa model sekans sayısı içinde olmalı. Eksik/geçersiz sekans `nil`, mevcut animasyon korunur. Aynı sekans yalnız baştan doğruysa yeniden başlar. İskeletsiz modelde sayısal indeks kabul edilebilir. |
| `engine.viewanim_info(p) → tablo veya nil` | Canlı kimlik gerekir. Oyuncu değilse veya viewmodel ayarlanmamışsa `nil`; aksi `{name,time,duration,done}` (index yok). Süreler saniye, döngülü sekans done olmaz; model sekansı bulunmazsa name boş metindir. |
| `engine.fire_bullets(p, seçenekler) → isabet_dizisi` | Canlı atıcı ve seçenek tablosu gerekir; sahiplik/oyuncu slotu şartı yok. Gecikme telafili anlık atış; ıskalar diziye eklenmez. Seçenekler ve hasar davranışı aşağıda. |
| `engine.melee(p, menzil=64, hasar=20) → hit veya nil` | Canlı atıcının gözünden ileri tek gecikme telafili iz. Iskada nil; canlıya kan/hasar, diğer yüzeye kurşun deliği olmayan toz efekti. Hit biçimi aşağıdakiyle aynı. |

`fire_bullets` seçenekleri: `count=1` (1–32 aralığına sıkıştırılır), `range=4096`,
`damage=10`, `spread={x=0,y=0}`, `from` (varsayılan göz), `dir` (varsayılan ileri),
`on_hit` (isteğe bağlı işlev). Spread yalnız x/y adlı alanları okur; iki rastgele
örneğin ortalamasıyla sağ/yukarı yönlerde saçılır. Özel dir normalize edilir;
sağ/yukarı eksenler atıcının bakışından kalır. Range ve damage için ayrıca aralık
sıkıştırması yoktur. Gecikme telafisi oyuncu komutu yürütülürken uygulanır.

Her `hit` `{ent,point,normal,group,part}` içerir; dünya isabetinde ent alanı yoktur.
`on_hit(hit)` her isabette çağrılır; sayıya çevrilebilir bir sonuç o saçmanın hasarını
değiştirir, diğer sonuçlar varsayılanı korur. Hatası çağrıya yayılır. Aynı hedefin
saçmaları toplanıp izlerden sonra tek T_Damage çağrısıyla uygulanır; hasar olayına
ilk izin bilgisi gider. Hedef hasar alabiliyorsa kan, değilse kurşun izi/toz çıkar.
T_Damage yoksa yalnız health azaltılır; toplam hasar pozitif değilse uygulanmaz.

`weapons_pistol.lua` ile aynı parametre biçimi:

```lua
engine.fire_bullets(player, {count=1, spread={x=0.01,y=0.01}, range=4096, damage=18})
engine.view_kick(player, 2)
```

### Fizik cisimleri

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.phys_box(id, kütle=30, yarı_boyut=nil) → yok` | Sahiplik gerekir. Yarı boyut vektörü verilmezse model sınırları, model yoksa varlık mins/maxs kullanılır; hesaplanan her yarı boyut en az 1. Açıkça verilen boyutlar pozitif olmalı. |
| `engine.phys_sphere(id, yarıçap, kütle=20) → yok` | Sahiplik gerekir. Pozitif yarıçaplı küre ekler. |
| `engine.phys_impulse(id, itki, nokta=nil) → bool` | Sahiplik gerekmez. Fizik gövdesi yoksa (geçersiz id dahil) false; varsa dünya noktasına itki uygular, true döner. Nokta verilmezse gövde merkezi kullanılır. |
| `engine.phys_blast(konum, yarıçap, kuvvet) → yok` | Yarıçap içindeki tüm fizik gövdelerine uzaklıkla azalan itki, biraz yukarı hareket ve dönme uygular. Fizik dünyası yoksa veya yarıçap pozitif değilse işlem yok; doğrudan sağlık hasarı vermez. |
| `engine.phys_remove(id) → yok` | Sahiplik gerekir. Varlığı silmeden fizik gövdesini kaldırır; gövde yoksa işlem yok. Solid/movetype değerlerini eski haline döndürmez. |

Eklemeler ortak 128 gövdelik havuzu kullanır. Aynı varlığın zaten gövdesi varsa
boyut/kütle değiştirilmeden başarıyla döner. Yeni gövdede kütle ≤ 0 ise 20 kullanılır;
geçersiz boyut, kapasite veya ayırma başarısızlığı Lua hatasıdır. Box hata metni
"no model" dese de model zorunlu değildir. Eklenen varlık SOLID_BBOX ve MOVETYPE_NONE
olur; konum/açıları fizik günceller. `z_phys 0` cisimleri dondurur. Kayıttan sonra
gövdeleri betik yeniden kurmalıdır.

## Sunucu kancaları

Oyun tablosundaki işlev olmayan/eksik kancalar atlanır. Save, persist ve player_input dışındaki
dönüşler kullanılmaz; classes bir alt tablodur.

| Kanca | Çağrı zamanı, argümanlar ve dönüş |
|---|---|
| `game.classes[sınıf](id)` | Harita varlığı ayrıştırıldıktan sonra, QC spawn aramasından önce. Eşleşen işlev varsa varlık Lua'ya ait yapılır ve QC spawn atlanır; QC aynı sınıfı bilse de Lua önceliklidir. Precache/map_start öncesinde çalışır. |
| `game.precache(harita_adı)` | QC harita doğuşları ve sınıf kancalarından sonra; yeni harita ve kayıt yükleme hazırlığında. Model/sesleri burada hazırlayın. |
| `game.map_start(harita_adı)` | Yeni haritada precache ardından. Geçerli Lua kayıt verisi yüklenirken çağrılmaz; eksik/geçersiz .zls başlığında yükleme sonrası yedek başlangıç olarak çağrılır. |
| `game.tick(zaman, dt)` | Her sunucu karesinde QC StartFrame ardından; iki argüman da saniye. Map_start veya load çalışmadan çağrılmaz. |
| `game.player_join(p)` | QC'nin oyuncuyu sunucuya yerleştirme olayı tamamlanınca. |
| `game.player_leave(p)` | Bağlantı kesme olayı QC'ye iletilmeden önce. |
| `game.player_spawn(p)` | QC PutClientInServer çalıştıktan sonraki oyuncu komutunda; ilk giriş/yeniden doğuş için. Silah sahiplenme kapalı olsa da çağrılır. Normal kayıt yükleme bu doğuş olayı değildir. |
| `game.player_input(p, girdi) → doğruluk_değeri` | Silahlar sahiplenilmiş ve oyuncu canlıysa her oyuncu komutunda, PlayerPostThink öncesinde. Girdi `{attack,attack_pressed,impulse,dt,time}`; attack bool, attack_pressed basma kenarı, impulse tamsayı, süreler saniye. Doğru sonuç impulse'u tüketir; false/nil QC'ye bırakır. |
| `game.persist(sıradaki_harita) → düz_veri` | Bölüm değişirken, eski harita hâlâ tamken. Dönüş sonraki bölümde `engine.persisted()` ile okunur; `nil` veya eksik kanca taşınan veriyi siler. |
| `game.map_end()` | Harita kapanırken Lua bağlamı kapatılmadan ve QC MapEnd'den önce. |
| `game.save() → düz_veri` | Kayıt sırasında; dönüş .zls içine serileştirilir. Kanca yoksa nil saklanır. |
| `game.load(veri)` | Geçerli .zls okunduktan ve rastgele akışlar geri yüklendikten sonra, yeni Lua bağlamında. Lua varlıklarını ve durumunu yeniden kurar. |

Silahlar sahiplenildiğinde canlı oyuncunun attack düğmesi QC'den gizlenir.
Player_input işlevi yoksa impulse da tüketilir. Ölü oyuncuda QC düğmeleri almaya
devam eder; yeniden doğuran tıklamanın yeni basış sayılması önlenir.

## İstemci (HUD) işlevleri

İstemci yalnız sunum yapar: aşağıdaki sekiz işlev vardır; sunucu işlevleri/sabitleri
bu tabloya eklenmez. Çizim koordinatları sol üstten başlar; `scr_sbarscale` ile
ölçeklenen sanal ekran kullanılır (genişlik en az 320). Çizimi draw kancasında yapın.
Yanlış argüman türü veya stat adı Lua hatasıdır; ortak istemci kotaları geçerlidir.

| İmza ve dönüş | Argümanlar, davranış ve sınırlar |
|---|---|
| `engine.log(...) → yok` | Metne çevrilen değerleri boşluklarla konsola yazar, satır sonu ekler. |
| `engine.time() → sayı` | İstemci zamanı `cl.time`, saniye. |
| `engine.map() → metin` | İstemcinin mevcut harita adı. |
| `engine.screen() → genişlik, yükseklik` | Son draw için hesaplanan sanal boyutlar; ilk değerler 320×200. Yeni init çağrısında henüz güncellenmemiş olabilir. |
| `engine.net(anahtar) → metin veya nil` | Sunucudan alınan değer; bilinmeyen anahtarda nil. İstemci önbelleği en çok 128 farklı anahtar tutar; dolunca yeni anahtarlar atlanır. |
| `engine.stat(ad) → tamsayı` | `health`, `armor`, `ammo`, `shells`, `nails`, `rockets`, `cells`, `weapon`, `frags`, `monsters`, `totalmonsters`, `secrets`, `totalsecrets`. Başka ad hata. |
| `engine.text(x, y, metin, altın=false) → yok` | 8×8 konsol karakterleri; doğru altın argümanı alternatif karakter kümesini seçer. Bayt başına 8 birim ilerler; x ekran genişliğine ulaşınca durur. Satır kaydırma/satır sonu yerleşimi yapmaz. |
| `engine.fill(x, y, genişlik, yükseklik, palet, alfa=1) → yok` | Koordinat/boyutları tamsayıya çevirip dikdörtgen çizer. Palet tamsayısının alt 8 biti kullanılır; alfa 0–1'e sıkıştırılır. |

Örnek HUD ile aynı veri okuma/çizme biçimi:

```lua
local got = tonumber(engine.net("tokens") or "0") or 0
engine.fill(5, 5, 100, 14, 0, 0.55)
engine.text(8, 8, "TOKENS " .. got, true)
```

## İstemci kancaları

| Kanca | Çağrı zamanı ve argümanlar |
|---|---|
| `game.init()` | Harita hazır olduğunda main tablosu yüklenince; önceden gelmiş net değerleri Lua tablosuna aktarılmadan önce. |
| `game.net(anahtar, değer)` | Bir net değeri Lua tablosuna yazıldıktan sonra; ikisi de metin. İlk açılışta bağlantı sırasında alınmış değerler için de çağrılır; yeniden gönderilen aynı değerde de çağrılabilir. |
| `game.draw(genişlik, yükseklik, zaman)` | Bağlantı signon'u tamamlanınca her çizim karesinde, 3B görüntü ve durum çubuğunun üstünde. Sanal boyutlar ve istemci zamanı (saniye). |
| `game.shutdown()` | İstemci bağlamı normal kapatılırken/bağlantı biterken; hata yüzünden kapatmada çağrılmaz. |

İstemci kancalarının dönüş değerleri kullanılmaz. Eksik veya işlev olmayan kanca atlanır.

## Kayıt/yükleme

1. Quake `.sav` biçimi korunur; Lua'nın sahip olduğu varlıklar boş slot olarak yazılır.
   Yanındaki `<kayıt>.zls`, `ZLS 1` başlığı, dört rastgele akışın durumu ve save
   dönüşünü tutar. Lua bağlamı yoksa eski yan dosya kaldırılır.
2. Save öncesinde normal kota yenilenir; save ve serileştirme bu bütçeyi paylaşır.
   Tablo, metin, sayı, boolean ve nil saklanabilir. Tablo anahtarları yalnız metin,
   sayı veya boolean olabilir. İşlev/thread/userdata, döngülü tablo ve derinliği
   16'yı aşan iç tablo hata verir (kök derinliği 0). Anahtarlar sıralanır; ortak tablo
   referansları ayrı kopyalar olur, metatable ve işleyiciler saklanmaz.
3. Yükleme hazırlığı main'i açar, harita sınıflarını ve precache'i çalıştırır;
   normal map_start atlanır. QC kayıt verisi geri geldikten sonra main **yeniden**
   açılır: modül önbelleği, Lua yerelleri, sahiplik, işleyiciler ve silah durumu tazedir.
   Precache kancası bu ikinci bağlamda tekrar çalışmaz; hazırlıkta precache edilen
   kaynaklar motor tarafında kalır.
4. Geçerli .zls varsa RNG geri alınır; veri boş Lua ortamında, metin olarak ve normal
   kota altında değerlendirilir, ardından load aynı bütçeyle çağrılır. Veri bozuksa
   bağlam/harita durur. .zls yoksa veya başlık/RNG satırı geçersizse load yerine
   map_start ile kurallar yeniden başlatılır. Bu yedek çağrı haritanın normal
   yükleme aşamasında değildir; içinde precache yapmaya güvenmeyin.
5. Load içinde Lua varlıklarını, olayları, fizik gövdelerini, silah durumunu ve HUD
   değerlerini yeniden oluşturun. Varlık kimliklerini kalıcı referans olarak saklamayın;
   oyuncular için slot/player dönüşümünü kullanın. .zls dosyasının yazmak için açılamaması
   konsola hata yazar; sonraki yazma/kapatma sonuçları ayrıca denetlenmez.

### Bölümler arası veri

`game.persist` verisinin ömrü oyuncunun QC `parm` değerleriyle aynıdır. Kurallar save ile ortaktır
(yalnız düz veri).

| Olay | `engine.persisted()` |
|---|---|
| `engine.changelevel`, QC veya konsol `changelevel` | eski bölümün persist dönüşü |
| Ölüp `restart` | değişmez: bölüm aynı başlangıçla yeniden açılır |
| `map`, menüden yeni oyun | `nil` |
| Kayıt yükleme | kayıttaki değer (`.zls` içinde ikinci değer olarak durur; eski kayıtlarda `nil`) |

Oyuncunun canını ve zırhını QC kendi kurallarıyla taşır; persist yalnız Lua'nın tuttuğu durum içindir.

Örnek oyunun dosya düzeni ve ilk değişiklikler: [example_lua/README.md](example_lua/README.md).
Gerçek örnekler: [sunucu main](example_lua/scripts/server/main.lua),
[HUD](example_lua/scripts/client/main.lua), [jetonlar](example_lua/scripts/server/coins.lua),
[soldier](example_lua/scripts/server/soldier.lua), [robot](example_lua/scripts/server/robot.lua), [silahlar](example_lua/scripts/server/weapons.lua),
[pickups](example_lua/scripts/server/pickups.lua). Sunucu örneği puanları oyuncu slotuyla,
varlıkları yeniden üretmeye yetecek düz veriyle saklar ve load içinde net değerlerini tekrar yollar.

## QuakeC ile ilişki

Lua, QuakeC arka ucunun yanında çalışır. Her varlığın tek sahibi vardır; genel
set/remove/model/hareket işlemleri yalnız Lua varlıklarını değiştirir. Okuma herkes
için açıktır. Hasar verme, oyuncu silahı/görünümü, ses ve fizik itkisi gibi yukarıda
belirtilen özel işlevler sahiplik denetimi yapmaz; bu yüzden "QC varlığına hiç yazamaz"
genellemesi doğru değildir. Lua sınıf kancası QC spawn işlevinden önceliklidir.

Lua köprüsünün **adıyla aradığı QC işlevlerinin tam listesi**:

| QC adı | Kullanım / yoksa davranış |
|---|---|
| `T_Damage` | damage, fire_bullets ve melee hasarını zırh/geri tepme/ölüm kurallarından geçirir. Parametreler hedef, saldıran (inflictor), saldıran, miktar. Yoksa yalnız health azalır; QC ölüm/pain mantığı çalıştırılmaz. |
| `PutClientInServer` | Harita başlangıcında adresi bulunur; çalışması sonraki oyuncu komutuna player_spawn bildirimi bırakır. Yoksa bu ad üzerinden doğuş tespit edilemez. |

Ayrıca `damage_attacker` ve `activator` QC **global alanları** adla okunur;
`th_pain`, `th_die`, `use` varlık alanlarına Lua olay işaretçileri atanır.
Bunlar ek QC işlev araması değildir. QuakeC'nin StartFrame, oyuncu ve diğer olağan
yaşam döngüsü çağrıları alttaki QC arka ucunda sürer.

Belge kapısı: depo kökünde `py -3 tools/api_check.py`.
