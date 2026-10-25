# Görev W — Lua silah sistemi

18 Ekim 2026. Teslim yalnızca `team/W_codex/` içindedir. Kaynak `zero_src_062.zip`,
`LUA_SERVER_API.md`, iki silah tasarım notu ve örnek Lua oyunudur. Motor çalıştırılmadı;
motor C kaynakları değiştirilmedi. Valve/Half-Life SDK kodu kullanılmadı.

## Teslim ve kullanım

- `scripts/server/weapons.lua`: kayıt tablosu, komut başına FSM, seçim, cephane ve kayıt.
- `scripts/server/weapons/{pistol,axe}.lua`: düzenlenecek silah tanımları.
- `scripts/server/weapons_pistol.lua`, `weapons_axe.lua`: bu tanımların birebir düz
  kopyaları. **0.6.2 yükleyicisi yalnız `[a-z0-9_]`, en fazla 32 karakter kabul eder.**
  Bu nedenle çekirdek `require("weapons_pistol")`/`require("weapons_axe")` kullanır.
  `run_tests.cmd` bu kopyaları her çalıştırmada yeniler; tanım değişince çalıştırın.
  Yeni `engine.*` adı veya C yükleyici değişikliği gerekmez.
- `scripts/server/main.lua`: özgün jeton/asker kancaları ve sınıfları korunup silah
  precache/join/leave/input/save/load bağlantıları eklendi. `coins.lua` ve `soldier.lua`
  özgün kopyalardır. Eski kayıtta weapons alanı yoksa ilk komutta varsayılan envanter açılır.
- `scripts/client/main.lua`: özgün jeton HUD'una ek olarak sağ altta şarjör/yedek.
  Jeton olmayan haritada da cephane görünür; baltada `0 / 0` gösterilir.
- `test_weapons.lua`, `lua_test_runner.c`, `run_tests.cmd`: bağımsız sahte motor testleri.
  `reference/`: zip'in değiştirilmeyen açılımı, Lua 5.4.7 kaynakları burada.
  `build/`: test yürütücüsü, nesneler ve derleme/test günlükleri; oyuna dağıtılmaz.

0.6.3 motor API'leri hazır olduğunda `scripts/` ağacını örnek oyuna uygulayın.
Mevcut 0.6.2 bu yeni API'leri sağlamadığından bu teslim o motor için çalışır oyun
iddiası taşımaz. Eksik API'yi sessizce geçip QC ile çift ateş eden bir geri dönüş yoktur.

## Durum makinesi

```text
join -> draw -> idle -> fire -> idle
                 |       +-> reload (şarjör boş ve yedek var)
                 +-> reload -> idle
                 +-> holster -> yeni model / draw -> idle
fire/draw/reload sırasında seçim -> pending -> holster -> draw
```

Reload sırasında seçim gelirse doldurma tamamlanıp cephane bir kez aktarılır,
sonra holster başlar. Fire sırasında seçim hasarı iptal etmez. Draw sırasında
aynı silahı seçmek bekleyen değişimi iptal eder. Holster başladıktan sonra son
geçerli farklı seçim hedefi günceller. Tanımsız slotlar yok sayılır.

Impulslar: 1 balta, 2 tabanca, tanımlanmışsa 3–9; 10 sonraki, 12 önceki,
20 doldurma (`bind r "impulse 20"` kullanıcı/oyun yapılandırmasının işidir).
İki silah da başlangıç envanterindedir; pickup/cephane toplama kuralı eklenmedi.

Her atış gerçek bir komutta başlar; uzun dt geçmişte birden fazla atış üretmez.
Tabanca yalnız `attack_pressed`, balta `attack` kullanır. Meşgulken gelen tetik
basışları kuyruklanmaz; yarı otomatikte hazır olduktan sonra yeniden basmak gerekir.
Son mermiden sonra fire bittiğinde otomatik reload; yedek yoksa idle ve boş tık.
Cephane yalnız reload bitişinde taşınır; negatif şarjör veya yedek oluşmaz.

## Sayılar ve varlık sözleşmesi

| Özellik | Tactical Pistol | Raven's Fury |
|---|---|---|
| Slot / model | 2 / `models/v_pistol.iqm` | 1 / `models/v_axe.iqm` |
| Başlangıç şarjör / yedek | 12 / 48 | sınırsız yakın dövüş |
| Temel hasar | 18 | 20 |
| Kafa | 45 (`18 × 2.5`) | ek çarpan yok |
| Menzil | 4096 | 64 |
| Yatay/dikey sapma | 0.01 / 0.01 | yok |
| En kısa atış aralığı | 0.25 s | 0.50 s |
| Draw / holster yedeği | 0.35 / 0.25 s | 0.30 / 0.25 s |
| Fire animasyonu yedeği | 0.25 s | 0.50 s |
| Reload yedeği | 1.60 s | yok |
| Balta temas gecikmesi | — | 0.20 s |
| Görüş tepmesi | −2 derece | yok |
| Sekanslar | draw, idle, fire, reload, holster | draw, idle, swing1, swing2, holster |

Draw/holster/fire/reload başlangıcında `viewanim(..., true)` ve ardından
`viewanim_info()` çağrılır. Aynı isimli, sonlu, pozitif duration tercih edilir;
yoksa tablodaki süre. Fire süresi aralıktan ve balta temasından kısa olamaz.
`done` bitine bağımlılık yok: küçük komutlar ve kayıt yüklemeleri aynı süre kuralını izler.

Baş ve kol isimleri aynı şey değildir: `group == 1` veya tam `part == "head"`
baş kabul edilir. Çarpan `fire_bullets` on_hit dönüşünde bir kez uygulanır;
global damage callback eklenmez. Sapmayı motor fire_bullets çözer; Lua tarafında
rastgele sayı üretilmez. Lag compensation, biriktirilmiş hasar, kan ve decal motordadır.
Balta `swing1`/`swing2` sırayla oynar, temas komutunda tek `engine.melee` çağrılır.

Sayılar Lua prototipinin ayarlarıdır. Tasarım notlarındaki MDL'lerin yeni IQM
sekanslarına dönüştürülmüş olduğu varsayılmadı. İki IQM ile yukarıdaki sekansların
oyuna sağlanması gerekir; bu görev model üretmez. Boş tık kaynağı
`weapons/tink1.wav` precache edilir (temel Quake varlık paketi gerektirir).

## Zaman, kayıt ve motor tarafında netleşecek konular

1. **İsimler aynen korunmuştur:** `claim_weapons`, `fire_bullets`, `viewmodel`,
   `viewanim`, `viewanim_info`, `view_kick`, `melee`, `net_set`; mevcut precache,
   sound/time/slot/player API'leri kullanılır. `aim` isteğe bağlı from/dir yerine
   fire_bullets varsayılan göz/bakış yoluna bırakılmıştır. `engine.set` ile oyuncu
   sahipliği veya QC silah alanları değiştirilmez.
2. **Komut zamanı:** oyuncunun saati `max(önceki + input.dt, input.time)` olur.
   `time` kare/komut bitiş damgası, `dt` yalnız bu yeni komutun simüle edilen
   süresi olmalıdır. Aynı kare damgasını paylaşan komutlar böyle ilerler; ileri
   gerçek damga boşluğu kapatır, geri damga saati geri sarmaz. Motor aynı komutu
   iki kez göndermemeli; sıra numarası olmadığından tekrar ayıklaması yapılamaz.
   `attack_pressed` sunucuda komut kenarı olmalı; render karesi kenarı olmamalıdır.
3. **Yetki:** claim precache'de çağrılır. QC'nin ateş/impulse tüketiminin kesilmesi
   yanında QC `weaponmodel`/animasyon yazılarının Lua viewmodel'ini ezmemesi gerekir.
   `player_input` canlı oyuncuların yetkili komutları için bir kez çağrılmalıdır;
   istemci tahmini hasar, cephane ve net_set yan etkilerini yeniden uygulamamalıdır.
   Ölüm/respawn kancası sözleşmede yok: motorun ölü oyuncuya silah komutu vermemesi
   ve yeniden doğuşta envanterin korunup korunmayacağının belirlenmesi gerekir.
4. **Animasyon geri bildirimi:** info yeni sekansı viewanim çağrısından hemen sonra
   yansıtmalı; geçersiz model/sekans nil/0 süreyle güvenle fallback'e düşebilmelidir.
   Büyük dt ile geçişlerde görsel sekans yeni başlarken mantıksal geçmiş süre
   tüketilmiş olabilir. Sekans saatini ayarlayan API yoktur. Özellikle load'da
   mantık kalan süreyi korur ama animasyon baştan başlar; görsel zaman eşlemesi
   için ileride seek parametresi gerekir. Yeni API ismi uydurulmadı.
5. **Hasar:** on_hit senkron, hasar uygulanmadan önce çağrılmalı; döndürdüğü hasar
   aynen kullanılmalı, motor/asker ikinci kafa çarpanı uygulamamalı. Spread motorun
   kayıtlı deterministik RNG akışını kullanmalı. `view_kick(-2)` işaretinin yukarı
   tepme olduğu motor tarafında doğrulanmalı. `melee` hit/miss efekt ve sesi
   sözleşmede belirtilmediği için Lua ikinci kan/decal üretmez.
6. **Kayıt:** düz, sürümlü tablolar; oyuncular entity kimliği yerine slot ile saklanır.
   Ammo kopyalanır, deadline kalan saniyeye çevrilir, yüklemede engine.time'a
   bağlanır. Bekleyen balta teması, seçim ve salınım sırası korunur. Tüketilmiş
   temas veya tabanca atışı tekrar yapılmaz. Map reset envanteri sıfırlar; eski
   sürümde eksik silah kaydı kabul edilir, bilinmeyen weapons sürümü açık hata verir.
   Timer'lar tick'te değil sonraki oyuncu komutunda ilerler; motorun düzenli komut
   üretmesi gerekir. Komutsuz oyuncuda gecikmiş temas ancak sonraki komutta çözülür.

## Doğrulama

`run_tests.cmd` MSVC 19.44 ile **arşivdeki Lua 5.4.7** kaynaklarından bağımsız bir
test yürütücüsü derler; motoru bağlamaz/başlatmaz. Yeni araç indirilmedi.
Runner io/os/debug/package/load/loadfile/dofile/string.dump sağlamaz; require
motorun düz modül adı kuralına uyar. Lua kotası/bellek sınırı burada emüle edilmez.

Sonuç: **1.789 assertion geçti, 0 hata.** `build/test_results.txt` ve
`build/compile.log` kanıttır. Kapsam: draw/fire/idle/reload/holster, yarı otomatik
basılı tutma, erken basış, 12 mermi/otomatik ve kısmi reload, boş tık sınırlaması,
seçim sırası/çevrim, gecikmeli iki balta salınımı, fire/reload/draw/holster ve temas
kayıtları, gerçek entity kimliği değişimi, düz kayıt verisi, oyuncu izolasyonu,
8/10/14 ms × 1.000 komutun aynı kare damgasıyla bağımsız beklenen atış sayısı,
artan/geri zaman damgası, örnek oyun kancaları ve jetonsuz/jetonlu HUD.

Bu testler gerçek motor on_hit/lagcomp/viewmodel uygulamasını veya varlıkların
varlığını doğrulamaz. Bunlar 0.6.3 entegrasyonunda ayrıca kabul edilmelidir.

## Depoda çalıştırma (25 Ekim 2026, Görev Y ile birlikte)

MSVC gerekmez; MSYS2 MinGW64 gcc ile, depodaki Lua kaynaklarından:

    gcc -O2 -w -IQuake/lua54 -include string.h tools/weapons/lua_test_runner.c Quake/lua54/l*.c -o runner.exe -lm
    cd sdk/example_lua && ../../runner.exe ../../tools/weapons/test_weapons.lua && ../../runner.exe ../../tools/weapons/test_pickups.lua

Beklenen: 1794 silah + 316 pickup kontrolü PASS. Yerden alma sistemi: `NOTLAR_pickups.md` (Görev Y).
