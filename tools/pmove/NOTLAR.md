# Görev T — zero_pmove / zero_pred

17 Ekim 2026 · Codex · Kaynak motor 0.5.7.

## Teslim ve durum

- `zero_pmove.h/.c`: C99, motordan bağımsız hareket çekirdeği.
- `zero_pred.h/.c`: 64 komutluk halka, ACK, yeniden oynatma ve yalnızca çizime uygulanan düzeltme yumuşatması.
- `test_zero_pmove.c`: sahte dünya, sayısal testler, özgün Quake karşılaştırması, gecikmeli tahmin ve performans.
- `run_tests.cmd`: mevcut VS 2022 Build Tools ile test; `run_tests.cmd asan` bellek denetimli sürüm.
- `Makefile`: GCC/Clang ile `make test`, `make sanitize`.
- `make_reference.py`, `test_reference.h/.c`, `reference_manifest.json`: özgün GPL Quake fonksiyonlarının test bağdaştırıcısı ve satır/SHA-256 kaydı.
- `build/test_msvc.log`, `build/test_asan.log`: çalıştırılmış test çıktıları.
- `reference/`: `zero_src_057.zip` dosyasının değiştirilmemiş açılımı; yalnızca okunur referans olarak kullanıldı.

**Sonuç: 267 kontrol, 0 hata.** Aynı sahte dünya cevaplarında, arşivden aynen alınmış özgün Quake fonksiyonlarıyla **10.000 ardışık komut durumu bit-bit aynı**. Beş komut geciken ACK'lerle 100 komutluk tahmin de **her komutta** gecikmesiz hareketle bit-bit aynı. AddressSanitizer çalıştırması da geçti; bellek hatası bildirmedi.

Bu sonuç motor entegrasyonunun veya gerçek BSP dünyasının testi değildir. `z_svtrace` ile gerçek sunucu karşılaştırmasını Claude'un entegrasyon adımı tamamlamalıdır. Motor exe'si çalıştırılmadı; motor dosyaları değiştirilmedi. Bu görevde yalnızca `T_codex/` altında çalışıldı. Önceki K klasöründeki çalışmaya dokunulmadı.

## Kaynak ve lisans

Yalnızca verilen GPL Quake/Quakespasm kaynaklarının `sv_user.c`, `sv_phys.c`, `mathlib.c`, `view.c` mantığı kullanıldı. Half-Life SDK veya başka motorun lisans kısıtlı kodu kullanılmadı. Teslim GPL-2.0-or-later; tam lisans `reference/LICENSE.txt` içinde. Kaynak arşivi SHA-256:

`ec7dfd8fa30f4de2a5f40f540259904c5fc30f6ae2802a3490b4cfb95e10220a`

Arşivin **759 dosyası** son durumda arşiv girişleriyle byte bazında SHA-256 karşılaştırıldı: **değişen dosya 0**. `make_reference.py` üretim kodunu kullanarak referans sonuç üretmez; 27 özgün fonksiyon gövdesini ayrı test birimine çıkarır. Test bağdaştırıcısı dünya sorgularını sahte dünyaya bağlar; VM/renderer/ağ başlatmaz. Think/touch yan etkileri stub'dır; yalnızca tanımlı zıplama yardımcısı PlayerPreThink yerine enjekte edilir.

## API adları ve gerekli ek alanlar

İstenen adların tamamı korundu: `zpm_move`, `zpred_init`, `zpred_push_cmd`, `zpred_ack`, `zpred_predict`, `zpred_smoothed_origin`, `ZPRED_CMDS=64`; mevcut alanlar yeniden adlandırılmadı veya sıralanmadı.

Taslak state tek başına özgün hareketi birebir üretmeye yetmiyordu. Şu alanlar **sona eklendi**:

| Alan | Gerekçe |
|---|---|
| `zpm_trace_t.nonbsp` | Trace `ent` numarası tek başına çarpılan nesnenin `SOLID_BSP` olup olmadığını anlatmaz. `SV_FlyMove` yalnızca BSP zemininde ONGROUND kurar. 0 = dünya/fırça, 1 = aktör/bbox. |
| `zpm_state_t.time` | `sv.time < teleport_time` ve su sıçraması bitişi için mutlak komut başlangıç zamanı gerekir. Double, her başarılı adımda `msec/1000.0` ilerler. |
| `oldorigin[3]` | `SV_CheckStuck` son geçerli konuma döner; ACK'ten tekrar üretilebilmesi için durumun parçasıdır. |
| `movedir[3]` | `SV_WaterJump`, çarpışmayla değişmiş mevcut hız yerine QC'nin kaydettiği çıkış yönünü tekrar uygular. |
| `view_ofs[3]` | `SV_CheckWater` baş örneğini bu yükseklikten alır; varsayılanı çekirdekte gizlice 22 kabul edilmedi. |
| `body_angles[3]`, `punchangle[3]`, `fixangle` | `SV_AirMove` gövde açısını, su/noclip ise `v_angle` kullanır. Gövde pitch/roll hesabı ve darbe açısı farklıdır; sadece yaw hesabına indirgenmedi. |
| `dead`, `solid`, `groundent` | Ölü oyuncunun giriş işleme farkı; legacy step-down koşulunun oyuncunun `solid` alanına bakması; zeminin kimliğinin korunması. `dead` = `health <= 0`. |

`zpred_t` opak ileri bildirim olarak bırakılmadı: çağıranın sabit boyutta ayırabilmesi için gövdesi başlıkta tanımlıdır. x64 yerel boyutlar: `zpm_state_t=176`, `zpm_cmd_t=32`, `zpred_t=3008` byte. Bunlar protokol boyutu değildir.

`zpred_t.replay_time/replay_active` salt-okunur teşhis/bağdaştırıcı alanlarıdır: her `zpm_move` öncesi komut başlangıç zamanı yayınlanır. Zamana bağlı dünya callback'i `user` üzerinden predictor'a erişip doğru dünya örneğini seçebilir. Çekirdek kapı/platform geçmişini kendisi tutmaz.

## Hareket sırası ve eşdeğerlik sınırı

`zpm_move` sırası özgün NetQuake sırasıdır:

1. Komut bakış açısını al → `SV_ClientThink`: punch azalması, gövde açısı/roll, waterjump veya noclip/water/air niyeti.
2. PlayerPreThink'in yalnızca tanımlı zıplama/buton bırakma yardımcısı.
3. `SV_CheckVelocity` → WALK için `SV_CheckWater` → gerekliyse gravity → `SV_CheckStuck` → `SV_WalkMove`; FLY için `SV_FlyMove`, NOCLIP için doğrudan hareket.
4. Komut zamanını ilerlet.

Float işlem sırası korunmuştur: `host_frametime` karşılığı double; `SV_FlyMove` zamanı/time_left float; kara ve hava ivmesinin farklı çarpım sırası; su `wishspeed *= 0.7` işleminin double sabiti; `STEPSIZE=18`, dört bump, beş düzlem, `STOP_EPSILON=0.1`, `SV_TryUnstick` sabit **0.1 saniyelik** yeniden denemeleri. Kaynak satırları kod yorumlarında ve eksiksiz olarak `reference_manifest.json` içindedir.

**Varsayılan sunucu profili:** `sv_altnoclip=1`, `sv_nostep=0`, `sv_maxvelocity=2000`, `cl_rollangle=2`, `cl_rollspeed=200`. Verilen altı alanlı params bu cvar'ları taşıyamadığından bu varsayılanlar sabitlendi. Bunlar değiştirilen oyunlarda birebir uyum iddia edilmez; Claude ya bu profili şart koşmalı ya da params sonuna açık sürümlü alanlar eklemelidir. Eski noclip yolu ayrıca sunulmadı.

`p.gravity`, oyuncuya uygulanacak etkin yerçekimidir. Özel edict `gravity` çarpanı varsa sunucu params'ı üretirken **float çarpımını önce** yapmalıdır. Orijinal `SV_AddGravity`'nin varsayılan çarpanı 1'dir.

Güvenlik farkları: `msec` sonlu ve **0 < msec <= 100** olmalı; geçersiz komut/params, NULL callback veya desteklenmeyen movetype durumunda işlem **no-op** olur. Süre gizlice bölünmez/sınırlandırılmaz; alt adım sayısı fiziği değiştirebilir. Uç/NaN/sonsuz girdiler için özgün motorun hata/sonsuz davranışı yeniden üretilmedi. Geçerli callback cevapları ve geçerli başlangıç durumu çağıranın sorumluluğudur.

### Rampa notu — kabul beklentisi ile özgün kaynak arasındaki sınır

45° rampada tam temasla başlayan sahte dünya testi 1 saniyede konumu değiştirmedi: **x=0, z=40**. Ancak Quake'in iz sürme boşluğuna benzeyen başlangıç yüksekliği **40.05** olunca aynı sürede **x=-3.997095, z=36.047005** oldu. **Özgün kaynak da yeni çekirdek de aynı sonucu verdi.**

Dolayısıyla “bütün 45° temas durumlarında hiç kaymama” ile mevcut `SV_WalkMove`'a birebir uyum aynı anda vaat edilemez. Kaynak WALK yolunda grounded oyuncuya da gravity uygular; kaymayı tamamen durduran yeni bir slope-stop kuralı eklenmedi. İstenen mutlak rampa sabitlemesi motorun iki tarafında birlikte yapılacak ayrı, açık bir davranış değişikliği olmalıdır. Bu kısmi kabul farkı gizlenmedi.

## QuakeC / oyun koduna bağımlı kalanlar

- `jump_speed_z` pozitifse normal WALK jump için mevcut `velocity.z` üzerine eklenir; yalnızca atama yapılmaz. `0` helper'ı kapatır. Buton Quake `button2` bitidir (`buttons & 2`); `FL_JUMPRELEASED=4096` zıplama tekrarını engeller.
- Yardımcı, su içindeki zıplama hızlarını water/slime/lava için 100/80/50 olarak modeller. Zıplama ve yüzme sesleri, `swim_flag`, animasyon ve saldırı mantığı burada yoktur.
- QC'nin su kenarını bulup `FL_WATERJUMP`, `movedir`, `teleport_time` kurması; boğulma/lava/slime hasarı; trigger/teleport/hasar/knockback; `nextthink`, `PlayerPreThink/PostThink`'in diğer kısımları host'tadır.
- `SV_Impact`, `SV_LinkEdict` ve oyunun touch fonksiyonları geometrik çekirdekte çağrılmaz. Özellikle hareket ortasında velocity/movetype değiştiren veya oyuncuyu silen touch, bu saf API'de temsil edilmez. Böyle bir mod için testteki “yan etkisiz hareket eşdeğerliği” tüm oyun karesine genellenemez.
- Sunucu mevcut QC PlayerJump'ı **bir kez** çalıştırmalıdır: helper kullanılacaksa aynı jump QC'de tekrar uygulanmaz. Özel mod jump kuralları için helper'ı kapatıp eşdeğer kuralları her iki tarafta kurmak gerekir; QC'nin tüm komutlarını bu çekirdek kendi başına çalıştıramaz.
- Her snapshot `dead/fixangle/solid/view_ofs` dahil kullanılan durumu taşımalıdır. Oyun kaynaklı ani konum değişimi için tahmin geçmişi `zpred_init` + başlangıç snapshot'ıyla yeniden kurulmalıdır; uzak teleport yalnızca görsel yumuşatmanın mesafe eşiğine bırakılmamalıdır.

## Dünya callback sözleşmesi

Trace süpürülmüş AABB döndürür; `mins=maxs=0` nokta sorgusudur. `fraction/endpos/normal/startsolid/allsolid` alanları aynı `SV_Move` davranışından gelmelidir; normal birim vektör, zemin dünya kimliği `ent=-1`'dir. Diğer kimlikler çağıran tarafından kararlı eşlenir. Callback eksik alanları varsayılan 0/`fraction=1` ile başlatılır; geçersiz cevaplar için ayrı bir düzeltici fizik icat edilmedi.

Standart oyuncu profilinde `SV_UserFriction`'ın sıfır hull sorgusu `MOVE_NOMONSTERS`'tır; normal gövde sorguları `MOVE_NORMAL`. API ayrı mask taşımadığı için sunucu bağdaştırıcısı bu nokta sorgusunu yalnızca dünya/fırça ile yapmalıdır. Oyuncunun kendisi her sorgudan dışlanmalıdır. `ct` sunucunun `SV_PointContents` sonucunu vermelidir; raw BSP current içerikleri (-9..-14) varsa host bunları Quake gibi WATER'a çevirmelidir.

Kapı/platform gibi nesneler callback geometrisinde bulunabilir; `nonbsp=0` BSP fırçayı, `nonbsp=1` aktörü anlatır. Aynı komutun yeniden oynatmasında aynı geometrinin verilmesi gerekir. `SV_PushMove` tarafından taşınma/ezilme, collision sorgusu dışında sunucu durumu değiştirebilir; çekirdek bunları öngörmez. Hareketli dünyanın geçmişi ve dış hareket olayları entegrasyonun işidir. Test dünyaları sabittir; hareketli platform taşıması için ağ testi yapıldı iddiası yoktur.

## Tahmin tamponu ve düzeltme

- Başlangıç: `zpred_init` → `zpred_ack(p, 0, tam_baslangic_durumu)`.
- Komutu **ağa gönderilecek biçime kuantize ettikten sonra** `zpred_push_cmd` çağırın; ilk sıra 1, 32-bit wrap sonrası 0 da geçerlidir.
- ACK durumu tam olarak o komut işlendikten sonraki durum olmalıdır. ACK'ten sonraki tüm komutlar saf hareket çekirdeğinde yeniden oynatılır; render `now` simülasyonu sürmez.
- Eski/tekrar/future ACK görmezden gelinir. Karşılaştırma modulo-2^32 yarım aralık kuralını kullanır; aynı anda 2^31 komutluk fark kabul edilmez.
- **64'ten fazla onaysız komut** olunca eski komutlar ezilir; boşluk varken tahmin kapanır, son sunucu durumu gösterilir. ACK saklanan aralığa ulaşıp bütün gerekli komutlar tekrar mevcut olunca tahmin kendiliğinden açılır. Elde olmayan komutlar tahmin edilmez.
- Düzeltme, eski ve yeni sonucu **aynı sıra numarasında** karşılaştırır; ACK ile predict arasına eklenen normal yeni hareket yanlışlıkla düzeltme sayılmaz.
- Küçük hata (`uzunluk < 32`) için önceki görsel ofsetin kalanı da hesaba katılarak ofset 100 ms'de doğrusal söner. 32 ve üzeri anında atlar. Fizik state'i hiçbir zaman yumuşatılmaz. ACK sonrası `zpred_predict`, ardından kare başına `zpred_smoothed_origin` çağrılmalıdır.
- İlk render zaman damgası yoksa ilk `smoothed_origin` ofsete zaman başlangıcını verir. `now` geri giderse ofset silinir. Dünya callback'leri prediction state'ini veya predictor'ı değiştirip iç içe predict çağırmamalıdır.

## Çalıştırılmış testler

| Kontrol | Sonuç |
|---|---|
| Düz koşu, 10 ms | Hızlar 32 → 60 → 88; konum 0.32 → 0.92 → 1.80; 320'ye ulaşır, bırakınca sıfır olur |
| 16'lık basamak | Çıkıldı: x=94.823296, z=40.031250 |
| 24'lük basamak | Çıkılmadı: x=47.968750, z=24.031250 |
| Çapraz duvar | x=47.968750'de kalır; y=77.897423'e kayar; özgün wall friction uygulanır |
| Zıplama | 1 ms açık Euler ile yükselme 45.427551; sürekli formül 270²/(2·800)=45.5625; ayrık adım farkı beklenir |
| Rampa | Yukarıdaki iki temas durumu özgün kaynakla bit-bit aynı |
| Su / hareket modları | 224 su hızı; boşta batma; water/slime/lava jump; NOCLIP/FLY/NONE geçti |
| Edge friction / stuck | Uçurumda hız 294.4; oldorigin kurtarma; allsolid durma; non-BSP zeminde ONGROUND kurmama geçti |
| Özgün kaynak kıyası | 10 sahne/mod × 1000 komut = 10.000 durum; **hepsi bit-bit aynı** |
| Gecikmeli ACK | 100 komut, ACK 5 komut geride; her komuttan sonra gecikmesiz sunucuyla bit-bit aynı |
| Yumuşatma | +10 düzeltmede 0 → 5 → 10 (0/50/100 ms); +100 anında atlar |
| Halka / sıra | 65'te fallback, ACK ile boşluksuz toparlanma, eski/gelecek ACK ve unsigned wrap geçti |
| Determinizm | İki adet aynı 1000-komut koşusu aynı hash: `5f04245b96641dc4` |

Gecikmeli ACK son durum hash'i: `23d5a97ceee6778e`. Hash'ler sıfırlanarak başlatılan yerel state bytes'ı üzerinden test kontrolüdür; kalıcı kayıt/protokol formatı veya farklı CPU/derleyici için garanti değildir.

Optimize MSVC ölçümü: **1000 zpm_move ortalama 0.170 ms = 0.170 µs/hareket**. 1 ms çözünürlüklü `clock()` tek 1000'lik koşuda 0 verebildiği için 100 adet 1000-komut grubu ölçüldü, grup başına ortalama raporlandı (toplam 100.000 çağrı / 17 ms). Bu yalnızca basit sahte dünya ölçümüdür; gerçek BSP/kapı/aktör taraması maliyeti değildir. ASan'ın ~1.290 µs ölçümü performans sonucu olarak kullanılmamalıdır.

Derleyici: MSVC 19.44; yeni kod/test `/std:c11 /O2 /fp:strict /W4 /WX` ile uyarısız. ASan `/O1 /Z7 /fsanitize=address` ile geçti. Kaynak C99 alt kümesindedir; makinede GCC/Clang bulunmadığından **GCC ile doğrulama yapılmadı**. Test için kopyalanmış eski fonksiyonlarda double→float ve gölgelenen ad uyarıları yalnızca `test_reference.c` biriminde kapatıldı; üretim dosyalarında kapatılmadı. Yeni derleyici indirilmedi.

## Tekrar çalıştırma

Windows: bu klasörde `run_tests.cmd`; bellek denetimi: `run_tests.cmd asan`. Betik VS 2022 Build Tools'un bu makinedeki yolunu kullanır. Üretilmiş `test_reference.c` teslimde vardır; yeniden üretmek isterseniz Python 3 ile `python -B make_reference.py` (standart kütüphane).

GCC/MinGW veya Linux:

```sh
gcc -std=c99 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math zero_pmove.c zero_pred.c test_zero_pmove.c test_reference.c -lm -o test_zero_pmove
./test_zero_pmove
```

`-ffast-math`/FMA contraction/reassociation açılmamalı; sunucu ve istemci aynı kayan nokta ayarlarını kullanmalı. x87 fazla hassasiyeti, farklı libm veya mimariler arasında bit-bit eşitlik ayrıca test gerektirir. Bu teslimin eşitlik kanıtı aynı yerel derleyici/CPU içindir.

## Protokol önerisi — Claude uygular

Mevcut NetQuake protokolü burada değiştirilmedi. Özelliği capability ile anlaşılmış yeni mesajlarla açın; eski istemci/legacy QC yolu aynı kalmalı. NetQuake'in “son alınan komutu sunucu karesinde kullanması” yerine, ACK'lenen her sıra numarası sunucuda **bir kez, o komutun süresiyle** simüle edilmelidir. Tekrarlanan paket/komut atılmalı; msec ve komut hızı sunucuda doğrulanmalıdır.

İlk uygulamada kayıpsız ve denetlenebilir tam alanları öneriyorum. Little-endian, alan bazında serileştirin; C struct'ını/padding'ini göndermeyin.

| İstemci komutu alanı | Bayt |
|---|---:|
| `sequence` uint32 | 4 |
| `forwardmove, sidemove, upmove` float32 × 3 | 12 |
| `angles` float32 × 3 | 12 |
| `buttons` uint32 | 4 |
| `msec` float32 | 4 |
| **Toplam komut yükü** | **36** |

Sunucu snapshot'ı `ack uint32` (4) + `params_revision uint32` (4) + tam hareket state'i (**168**) = **176 bayt** yük:

| State alan grubu | Bayt |
|---|---:|
| origin, velocity, v_angle, mins, maxs (15 × float32) | 60 |
| flags, movetype (2 × int32) | 8 |
| teleport_time, waterlevel, watertype, jump_speed_z (4 × float32) | 16 |
| time float64 | 8 |
| oldorigin, movedir, view_ofs, body_angles, punchangle (15 × float32) | 60 |
| fixangle, dead, solid, groundent (4 × int32) | 16 |
| **Tam state** | **168** |

Mesaj opcode'u 1 bayt seçilirse toplamlar komut için **37**, snapshot için **177** bayt olur; UDP/kanal başlığı, paket birleştirme ve diğer entity güncellemeleri buna dahil değildir. Sadece `origin+velocity+flags` (28 bayt) gönderilmesi bu API'nin su/teleport/stuck/gövde açısı yeniden oynatması için yetersizdir.

Altı params float32 alanı **24 bayt**; revision uint32 ile harita başında/değiştiğinde **28 bayt** parametre yükü gönderin. Eksik revision ile komut yeniden oynatılmamalı. Daha sonra move int16 / angle uint16 veya snapshot delta sıkıştırması yapılabilir; her durumda **istemci de sunucu da çözülmüş, aynı kuantize komutu** kullanmalıdır. Eski progs.dat veya istemci için yeni biçim zorunlu tutulmamalıdır.
