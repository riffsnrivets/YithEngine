# Zero Engine — Lua betikleri (SDK adım 3–4, motor 0.5.0)

Dosyalar: `<oyun klasörü>/scripts/server/main.lua` (+ `require("ad")` → `scripts/server/ad.lua`).
`main.lua` yoksa oyun saf QuakeC çalışır. Varsa QuakeC oyunu aynen sürer; Lua kendi
yarattığı (veya haritada QuakeC'nin tanımadığı sınıflardan sahiplendiği) varlıkları yönetir.
Her varlığın tek sahibi vardır: Lua, QuakeC'nin varlığına yazamaz, okuyabilir.

## Oyun kancaları (main.lua'nın döndürdüğü tablo)
| Kanca | Ne zaman |
|---|---|
| `game.precache(mapname)` | her harita yüklenişinde (yeni harita ve kayıt yükleme); model/ses precache burada |
| `game.map_start(mapname)` | yeni harita başlarken (kayıt yüklenirken çağrılmaz) |
| `game.tick(time, dt)` | her sunucu karesi, QuakeC StartFrame'den sonra |
| `game.player_join(p)` / `game.player_leave(p)` | oyuncu girişi / çıkışı |
| `game.map_end()` | harita kapanırken |
| `game.classes["sinif"] = function(id)` | haritadaki sınıfı sahiplen; QuakeC'de aynı adlı spawn fonksiyonu olsa da Lua önce gelir |
| `game.save()` → tablo | kayıtta; sadece düz veri (tablo, metin, sayı, mantıksal) |
| `game.load(veri)` | kayıt yüklenince; Lua varlıklarını bu yeniden kurar |

## engine.*
`log, time, random, players, precache_model, precache_sound, spawn, remove, owned, get, set,
setmodel, setsize, think(id, gecikme, fn), on(id, "touch"|"blocked"|"damage"|"die"|"use", fn), sound(id, kanal, ad,
ses, zayıflama), centerprint(oyuncu, metin), trace(bas, son [, yoksay]), find(sinif [, sonraki]),
net_set(oyuncu|0, anahtar, değer), player(slot), slot(id)`

`net_set`: istemci betiğine (HUD) değer yollar; 0 = herkes. Güvenilir kanaldan gider, yeniden bağlanma ve
kayıt yüklemede kendiliğinden tekrar gönderilir. Varlık kimlikleri kayıt yüklemede değişir, oyuncu slotları değişmez.
Vektörler `{x=, y=, z=}` veya `{1, 2, 3}`. Sabitler: `engine.SOLID_*`, `engine.MOVETYPE_*`, `engine.EF_*`.

### Ses (0.6.4)
| Fonksiyon | Ne yapar |
| --- | --- |
| `sound(id, kanal, ad [, ses [, zayıflama]])` | Varlıktan çalar (varlığın merkezinden). Kanal 0 kendiliğinden seçilir; 1–7 aynı varlık+kanaldaki sesi keser |
| `sound_at(konum, ad [, ses [, zayıflama]])` | **Dünyadaki bir noktadan** çalar (duvardaki tuş takımı, kıvılcımlı kablo, uzak alarm). Başka bir sesi kesmez |

Kural: bir yerden gelen sesi **asla yakındaki bir karakterden çalma**. Half-Life'ta tuş takımı sesi güvenlik
görevlisinin üstünden çalındığı için ağzı onunla oynuyordu. İleride dudak senkronu gelince ağzı yalnız konuşma olarak
işaretlenen sesler oynatacak; tuş, adım, silah sesleri için `sound_at` ya da sesin gerçek kaynağı olan varlık kullanılır.

Ses dosyaları: WAV, 8/16 bit, mono **veya stereo** (stereo yüklenirken teke indirilir; konumlu sesler karıştırıcıda
yönlendirilir), her örnekleme hızı. Motor sesleri 44,1 kHz'e pencereli sinc ile çevirir (eski Quake örnekleri
tekrarlıyordu; ölçüm: `tools/sound/test_resample.c`). `sndspeed 11025` eski Quake'in boğuk sesini geri getirir.

### Yaratıklar (0.5.7)
| Fonksiyon | Ne yapar |
|---|---|
| `seq(id, ad|indeks)` → indeks | iskelet modelinde sekans başlatır (aynı sekans oynuyorsa saati sıfırlamaz) |
| `seq_info(id)` → `{name, index, time, duration, done}` | çalan sekans |
| `walkmove(id, yaw, mesafe)` → bool | Quake canavar yürüyüşü: merdiven çıkar, kenardan düşmez |
| `droptofloor(id)` → bool | yere indirir |
| `takedamage(id, can)` | oyunun hasar kuralları (QuakeC T_Damage, zırh, patlamalar) bu varlığa işler; `can<=0` kapatır |
| `damage(hedef, saldiran, miktar)` | QuakeC T_Damage üzerinden hasar verir |
| `can_see(id, hedef)` → bool | göz hizasından görüş hattı |
| `attachment(id, "muzzle"|"eyes"|...)` → vektör | iskelet bağlantı noktasının dünya konumu (sunucu pozu) |
| `effect("gunshot"|"blood"|"spark"|"explosion", konum)` | efekt |
| `muzzleflash(id)` | namlu ışığı |

Olaylar: `damage(self, saldiran, miktar, hit)`, `die(self, saldiran, hit)`, `use(self, kullanan)`.
`hit = {group, part, point, dir}` — group: modelin `.zsk` hitbox grubu (soldier: 1 kafa, 2 göğüs, 3 karın,
4/5 kollar, 6/7 bacaklar; 0 = bilinmiyor/sıçrama hasarı), part: kemik adı, dir: atışın yönü
(ölüm yönü için). Vuruş tespiti sunucuda modelin o anki pozuyla yapılır.

### Oyuncu silahları (0.6.3)
| Fonksiyon | Ne yapar |
|---|---|
| `claim_weapons(true)` | QuakeC silah kodu artık ateş tuşunu ve impulse'ları görmez; `game.player_input` görür |
| `aim(oyuncu)` → `{origin, forward, right, up}` | göz konumu ve bakış vektörleri |
| `fire_bullets(oyuncu, {count, spread={x,y}, range, damage, from, dir, on_hit})` → isabetler | anlık atış, gecikme telafili; aynı hedefe isabetler tek hasarda toplanır; dünyada kurşun izi, canlıda kan. `on_hit(hit)` bir sayı dönerse o isabetin hasarı o olur (kafa çarpanı vb.) |
| `melee(oyuncu, menzil, hasar)` → isabet ya da nil | tek iz (balta) |
| `viewmodel(oyuncu, "models/v_x.iqm")` | birinci şahıs modeli (precache şart; "" = yok) |
| `viewanim(oyuncu, ad|indeks, baştan)` → indeks | birinci şahıs sekansı; `baştan` = aynı sekans yeniden (her atış) |
| `viewanim_info(oyuncu)` → `{name, time, duration, done}` | |
| `view_kick(oyuncu, derece)` | geri tepme (namlu yukarı) |

Kanca: `game.player_input(oyuncu, {attack, attack_pressed, impulse, dt, time})` — her oyuncu komutunda
(tahminli istemcide komut başına ~8–14 ms, değilse kare başına). `true` dönerse impulse alınmış sayılır;
dönmezse impulse QuakeC'ye gider (hileler: impulse 9, 255 …).
İsabet tablosu: `{ent (dünya ise yok), point, normal, group, part}`.

Kanca: `game.player_spawn(oyuncu)` — QuakeC `PutClientInServer` her çalıştığında (ilk giriş, deathmatch'te
yeniden doğuş, tek oyunculuda seviye yeniden başlarken), oyuncunun bir sonraki komutunda. Kayıt yüklemede çağrılmaz.
`cvar(ad)` → sayı, metin (salt okunur; şifre/rcon değişkenleri okunamaz; yoksa nil).

## İstemci betiği — `scripts/client/main.lua`
Sadece sunum: sunucudan gelen değerleri ve oyuncu istatistiklerini okur, çizer; oyunu değiştiremez.
| Kanca | Ne zaman |
|---|---|
| `game.init()` | harita hazır |
| `game.net(anahtar, değer)` | sunucu betiği bir değeri değiştirdi |
| `game.draw(w, h, zaman)` | her kare, 3B görüntü ve durum çubuğunun üstünde |
| `game.shutdown()` | bağlantı biterken |

`engine.log, time, map, screen() → w,h, net(anahtar), stat(ad), text(x, y, metin [, altın]), fill(x, y, w, h, palet [, alfa])`
`stat`: health armor ammo shells nails rockets cells weapon frags monsters totalmonsters secrets totalsecrets.
Kota `z_lua_cl_quota` (50000/kare), bellek `z_lua_cl_mem` (4 MiB). Bozulan istemci betiği sadece kendini kapatır.

## Sınırlar
- Kare başına komut kotası `z_lua_quota` (100000), bellek `z_lua_mem` (8 MiB).
- `io, os, debug, package, load, loadfile, dofile, string.dump` yok; bytecode kabul edilmez.
- `math.random` motorun kayıtlı oyun akışı (randomseed yok) → davranış izi tekrarlanabilir.
- Hata ya da kota/bellek aşımı: Lua bağlamı durur, harita hata mesajıyla kapanır
  (yetkili sunucu kuralsız devam etmez).

## Komutlar
`z_lua` / `z_lua_cl` (durum, bellek, süre), `z_lua_selftest` (12 kum havuzu testi), `z_gameapi`, `z_gameapi_selftest`.

Örnek: `sdk/example_lua/` — başlangıç noktası çevresinde dönen jetonlar, toplayınca puan.
