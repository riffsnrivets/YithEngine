# Zero Engine — Lua sunucu betikleri (SDK adım 3, motor 0.4.8)

Dosyalar: `<oyun klasörü>/scripts/server/main.lua` (+ `require("ad")` → `scripts/server/ad.lua`).
`main.lua` yoksa oyun saf QuakeC çalışır. Varsa QuakeC oyunu aynen sürer; Lua kendi
yarattığı (veya haritada QuakeC'nin tanımadığı sınıflardan sahiplendiği) varlıkları yönetir.
Her varlığın tek sahibi vardır: Lua, QuakeC'nin varlığına yazamaz, okuyabilir.

## Oyun kancaları (main.lua'nın döndürdüğü tablo)
| Kanca | Ne zaman |
|---|---|
| `game.map_start(mapname)` | QuakeC haritayı kurduktan sonra; precache sadece burada / sınıf kurulumunda |
| `game.tick(time, dt)` | her sunucu karesi, QuakeC StartFrame'den sonra |
| `game.player_join(p)` / `game.player_leave(p)` | oyuncu girişi / çıkışı |
| `game.map_end()` | harita kapanırken |
| `game.classes["sinif"] = function(id)` | haritada QuakeC'nin bilmediği sınıfı sahiplen |

## engine.*
`log, time, random, players, precache_model, precache_sound, spawn, remove, owned, get, set,
setmodel, setsize, think(id, gecikme, fn), on(id, "touch"|"blocked", fn), sound(id, kanal, ad,
ses, zayıflama), centerprint(oyuncu, metin), trace(bas, son [, yoksay]), find(sinif [, sonraki])`
Vektörler `{x=, y=, z=}` veya `{1, 2, 3}`. Sabitler: `engine.SOLID_*`, `engine.MOVETYPE_*`, `engine.EF_*`.

## Sınırlar
- Kare başına komut kotası `z_lua_quota` (100000), bellek `z_lua_mem` (8 MiB).
- `io, os, debug, package, load, loadfile, dofile, string.dump` yok; bytecode kabul edilmez.
- `math.random` motorun kayıtlı oyun akışı (randomseed yok) → davranış izi tekrarlanabilir.
- Hata ya da kota/bellek aşımı: Lua bağlamı durur, harita hata mesajıyla kapanır
  (yetkili sunucu kuralsız devam etmez).

## Komutlar
`z_lua` (durum, bellek, süre), `z_lua_selftest` (12 kum havuzu testi), `z_gameapi`, `z_gameapi_selftest`.

Örnek: `sdk/example_lua/` — başlangıç noktası çevresinde dönen jetonlar, toplayınca puan.
