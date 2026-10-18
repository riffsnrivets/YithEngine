# Görev V — zero_lagcomp

17 Ekim 2026 · Codex · Motor 0.5.7 ve Görev T teslimi.

## Teslim ve doğrulama

- `zero_lagcomp.h/.c`: bağımsız C99 geçmiş, aradeğerleme, hedef zaman, ön eleme, geri sarma ve restore çekirdeği.
- `test_zero_lagcomp.c`: sahte varlık dünyası; gerçek motor/harita/VM başlatmaz.
- `run_tests.cmd`: MSVC; `run_tests.cmd asan`: AddressSanitizer.
- `run_tests.sh`: GCC/Clang; `--sanitize`: ASan+UBSan. Ayrıca `Makefile`.
- `test_support/zero_pmove.h/.c`: T tesliminden **değiştirilmeden** kopyalanmış test bağımlılığı; üretim lagcomp bu dosyalara bağımlı değildir.
- `build/test_msvc.log`, `build/test_asan.log`: çalıştırılmış testlerin çıktıları.

**MSVC sonucu: 20.718 kontrol, 0 hata. AddressSanitizer: aynı 20.718 kontrol, 0 hata; bellek hatası bildirilmedi.** Yeni kod `/std:c11 /fp:strict /O2 /W4 /WX` ile uyarısız derlendi. ASan `/O1 /Z7 /fsanitize=address` kullandı. Kaynak C99 alt kümesindedir; makinede GCC/Clang bulunmadığından GCC/Clang betikleri bu makinede çalıştırılmadı.

Yalnızca `V_codex/` altında dosya oluşturuldu/değiştirildi. Motor dosyaları ve T teslimi değiştirilmedi; motor exe'si çalıştırılmadı. Yeni derleyici veya SDK indirilmedi. Half-Life/Source SDK kodu/başlığı kullanılmadı. Kod GPL-2.0-or-later olarak özgün yazıldı; T test bağımlılığı da mevcut GPL Quake türevidir.

## Bellek ve temel davranış

İstenen bütün adlar korundu: `ZLC_MAX_ENTS=600`, `ZLC_HISTORY=64`, `zlc_record_t`, `zlc_t`, `zlc_size`, `zlc_init`, `zlc_record`, `zlc_forget`, `zlc_state_at`, `zlc_target_time`, `zlc_rewind`, `zlc_restore`, `zlc_move_fn`. Verilen record alanları ve sırası değiştirilmedi.

- Çekirdekte malloc/calloc/realloc/free, motor başlığı, işletim sistemi API'si veya değiştirilebilir global durum yoktur. Çağıran tek arena ayırır; `zlc_init` onu başlatır. Bir world, bir simülasyon thread'inde kullanılır.
- Yerel x64 değerleri: `sizeof(zlc_record_t)=72`, hizalama **8**, 600 varlık için arena **3.168.056 byte** (yaklaşık 3,02 MiB). Yapının padding'i vardır; bu yerel boyut bir ağ/kayıt formatı değildir.
- `max_ents` slot sayısıdır; kimlikler **0..max_ents-1**. 0 da geçerli kimliktir; dünya edict'ini kaydetmek zorunda değilsiniz. `shooter=-1` hariç tutulan varlık yok demektir. Kapasite 1..600 dışında ise `zlc_size=0`, init başarısızdır.
- Arena sabit adresli ve uygun hizalı kalmalıdır. İç pointer'lar nedeniyle arena memcpy ile taşınmaz; aktif oturumda yeniden init yapılmaz veya serbest bırakılmaz. Motor hunk/arena kullanabilir; standart malloc kullanımı çekirdeğin zorunluluğu değildir.
- Her varlığın bağımsız 64 kayıt halkası vardır. Aynı zaman damgası son kaydı değiştirir; eski zaman damgası ve bozuk/sonlu olmayan record reddedilir. Harita/zaman epoch değişince reset gerekir.
- `zlc_state_at` geçmiş yoksa/argüman hatalıysa 0 döndürür, out'a dokunmaz. Geçmişin dışında en eski/en yeni örneğe sınırlar; **extrapolation yapmaz**. 72 Hz'de 64 örnek yaklaşık 0,875 saniyelik 63 aralığı kapsar.

## Aradeğerleme ve kesintiler

Konum ve mins/maxs doğrusal aradeğerlenir. Açılar en kısa yaydan gider; ara değerler [0,360) aralığına getirilir. **350° → 10° ve 359° → 1° ortası 0°**; 180° eşit uzaklıkta kaynak farkının işareti korunur. Tam kayıt zamanında özgün record bytes'ı aynen döner.

`ZLC_F_TELEPORTED=1`, **yeni kayda girerken** oluşan ışınlanmayı belirtir. İki kayıt arasında eski kayıt tutulur; yeni kaydın zamanında yeni durum seçilir. Aradaki duvarlardan/boşluktan geçen sahte bir konum üretilmez. Işınlanma sonrası yeni → sonraki normal örnek aradeğerlenebilir.

`seq_time`, `zero_skel_sv.c` içindeki `ZSV_Time` gibi **sarmalanmamış geçen süre** olmalıdır. Döngü sonunda süreyi sıfırlamayın; loop işlemini iskelet kütüphanesi yapar. Aynı frame, artan/eşit seq_time ve normal devam halinde süre aradeğerlenir. Frame değişince, süre geriye gidince veya yeni kayıtta `ZLC_F_ANIM_RESTARTED=2` varsa eski frame/seq_time yeni kayıt anına kadar tutulur; konum yine aradeğerlenebilir. Yeniden başlatılan aynı sekans yeni örnekte daha büyük zamana ulaşmış olsa bile ANIM_RESTARTED bu sınırı belirtir.

`flags` burada lagcomp metadata'sıdır; **edict FL_* alanı değildir**. Callback bunu doğrudan `e->v.flags` içine yazmamalıdır.

## Gerekçeli API ekleri

| Ek | Gerekçe / sözleşme |
|---|---|
| `zlc_alignment()` | Boyut API'si tek başına byte tamponunun uygun hizasını anlatmıyordu. Yanlış hizalı init güvenle reddedilir. |
| `zlc_reset(w)` | Yeni harita, geriye giden oyun saati veya sunucu epoch değişiminde bütün geçmişi temizler. Aktif oturumda 0 döner; backup kaybolmaz. Reader ve padding ayarı korunur. |
| `zlc_set_reader(w, read)` ve `zlc_read_fn` | Önerilen move callback'i canlı durumu **okuyamıyor**. Son geçmiş kaydı ile ateş anındaki gerçek durum farklı olabilir. Reader gerçek canlı backup'ı alır; son tick'i restore etmek oyuncuyu yanlış yere götürmez. |
| `zlc_set_padding(w, float)` | Ön eleme varsayılan 1 birim genişler. İskelet hitbox'larının fizik kutusunu aşması veya kalın ray için daha büyük, sunucunun bildiği güvenli bir sınır seçilebilir. Son isabeti büyütmez. |
| `zlc_session_active(w)` | Host hata/cleanup yolunda oturumun açık olduğunu bilip restore edebilsin. |

Reader aynı `user` bağlamıyla çağrılır; 1 = canlı/geçerli, 0 = yok/uygun değil. Varsayılan reader yoksa son kayıt **canlı durumla aynıdır** sözleşmesi geçerlidir. Gerçek entegrasyonda reader kullanılması önerilir: T testiyle de gösterildiği gibi canlı x=70, son geçmiş x=20 iken doğru restore x=70 olmalıdır.

**Restore güvenliği:** `moved/n` özgün API uyumu ve teşhis için korundu; gerçek rollback listesi içeridedir. Çağıran listeyi eksik/yanlış verse bile bütün taşınmış, hâlâ geçerli slotlar geri konur. Geçmiş backup olarak kullanılmaz; canlı backup ayrı tutulur ve `memcpy` ile saklanır. `move=NULL` ise oturumun orijinal move/user çifti kullanılır; aksi halde çağıranın restore callback'i kullanılır. Aktif oturum yoksa restore no-op'tur.

## Zaman hesabı ve güven sınırı

`zlc_target_time(cmd_time, latency, lerp, maxunlag, now)`:

**target = cmd_time − RTT/2 − lerp**, sonuç **[now − maxunlag, now]** içine sınırlanır. Başlangıç `sv_maxunlag` önerisi **0,2 s**. Gelecekteki cmd_time ayrıca şimdiye çekilir; geleceği yazarak ölçülen gecikmeyi iptal edemez. Negatif/bozuk gecikme veya lerp 0 sayılır; bozuk/negatif maxunlag geri sarmayı kapatır. Geçersiz now için 0 döner; host zaten geçerli oyun saati sağlamalıdır.

- `latency`, istemcinin söylediği sayı değil **sunucunun ölçtüğü RTT** olmalı. RTT zaten ikiye bölünmüşse ikinci kez bölmeyin. Örneğin RTT 160 ms + lerp 20 ms → 100 ms telafi.
- `cmd_time`, ham istemci saati veya serbest seçilen “ben bu anda ateş ettim” alanı değildir. T'nin sıra numarası ve doğrulanmış komut zaman çizelgesiyle sunucu saatine eşlenmiş, sunucunun kabul ettiği başlangıç zamanı kullanılmalı. Süre/hız bütçesi, gelecekte komut ve tekrar paket denetimleri host'tadır.
- Verilen formülde RTT/2 bir kez çıkarılır. Girdi zamanına tek yön gecikme daha önce uygulanmışsa bu işlevi bir kez daha uygulamak **çifte telafi** olur; host zaman alanının tanımını tekleştirmeli.
- `lerp`, istemcinin gerçekten kullandığı ve sunucunun izin verdiği interpolasyon süresidir; sahte büyük lerp/RTT ile geçmişe erişim uzatılmamalı. Son sınır yine sunucunun maxunlag değeridir.
- Ham `zlc_state_at`/`zlc_rewind` now/maxunlag almaz; anti-cheat zaman doğrulaması bunlarda sihirli biçimde yapılmaz. Rewind'e yalnızca bu yardımcıdan geçen, doğrulanmış hedef verilmeli.
- En yeni geçmiş örneği hedef zamandan bile eskiyse `zlc_rewind` o varlığı **canlı bırakır**. Tek başına state_at'ın en yeniye clamp davranışını kullanıp çok eski bir varlığı yanlışlıkla daha da geriye taşımaz. Her uygun varlık her tamamlanan tick'te kaydedilmelidir; hareketsiz diye kayıt atlamayın.

## Geri sarma oturumu ve ön eleme

Ön eleme, **sonlu ışın segmenti** ile geçmiş ve canlı kutuların birleşmiş AABB'sini karşılaştırır. Kutular `origin + mins/maxs` şeklinde dünya eksenlerine göre değerlendirilir; configurable padding eklenir. İki konumun birleşimi bilerek muhafazakârdır: fazla aday olabilir, kesin isabet değildir. Ateş eden hiçbir zaman taşınmaz. Bir noktalık segment de güvenli çalışır.

Önce tüm adaylar ve canlı backup'lar hazırlanır. `moved[]` kapasitesi yetmiyorsa **-1, sıfır taşıma**; “sığanları taşı, kalanları bugünde bırak” yapılmaz. Geçerli adaylar artan ent sırasıyla taşınır. Restore ters sıradadır. 0 aday oturum açmaz; iç içe rewind -1 verir. Fonksiyonun başarısızlık durumlarında move callback'i çalıştırılmaz.

Oturum sırasında record çağrıları yok sayılır: geri sarılmış durum geçmişe yazılmaz. `zlc_forget` aktifken de çalışır ve ilgili slotun restore'unu iptal eder; silinip yeniden kullanılan edict eski konumla diriltilmez. Yeni varlık ilk normal record tick'inde yeni geçmişine başlar. Callback içinden mutating API'ye yeniden giriş/longjmp yapılmamalıdır.

İskelet kutuları fizik AABB'sinden taşıyorsa ön eleme konservatif olmalıdır: model/ölçek/poz için güvenli bir AABB sağlanmalı veya bilinen en büyük taşma padding'e eklenmeli. Padding yalnızca aday taramasıdır; asıl isabet toleransı olarak kullanılmaz. Döndürülmüş local bounds'u doğrudan dünya AABB'si sanmayın.

## Motor entegrasyon sırası

1. Map load'da motor arenasından `zlc_size(max_ents)` ayırıp init edin; reader kurun. Model kimliği/ölçeği veya edict nesli değişince `zlc_forget`. Harita/epoch değişiminden önce açık oturumu restore edin, sonra reset edin.
2. Geçmişi, **bütün varlıkların fizik/pusher işlemleri ve PostThink'i tamamlanınca**, tek bir kararlı server_time ile kaydedin. Konum/açı/boyut/frame yanında aynı andaki seq_time alınmalı; farklı zamanlardaki alanlar birleştirilmemeli. Kontrol edilecek oyuncu/NPC gibi hedefleri kaydedin; dünya, kozmetik nesneler, roket ve trigger'ları varsayılan hedef listesine sokmayın.
3. Ateş sunucu karesinin ortasında gelirse reader o andaki gerçek dünyayı alır; geçmiş ise tamamlanmış karelerin geçmişidir. Aynı now/server clock alanını kullanın. `sv.time` değerini global olarak geçmişe almayın.
4. Yalnızca sunucunun cephane/buton/ateş aralığı denetiminden geçen **oyuncu hitscan** sorgusunda target_time hesaplayın. Geçerli atış ışını ve yeterli moved tamponuyla rewind çağırın; sonucu -1 ise aynı atışta bugünün dünyasında güvenli normal test yapın veya açıkça reddedin. Kısmen geri sarılmış dünya yoktur.
5. Move callback'i origin/angles/mins/maxs/frame ve geçici animasyon override'ını uygulasın; alan sınırları güncellenip **touch tetiklemeyen** relink (`SV_LinkEdict(e, false)` benzeri) yapılsın. Think, physics, pickup, hasar, ses veya animation event yürütülmesin. Reader/move için motorun record dışında tuttuğu cache/ölçek/model alanlarının korunması da bağdaştırıcının işidir.
6. Dünya/kapı engelini ve hedefleri normal iz sürme yoluyla test edin; iskelet kesin testini geçmiş pozla yapın. Sonucu (ent + generation, vuruş grubu, nokta) kopyalayın. **Hemen restore**, ancak sonra QC hasar/knockback/ölüm kodu. Hata/erken çıkış yolları da restore etmeli; callback longjmp ile oturumu terk etmemeli.

### QuakeC `traceline` / SDK

Normal `PF_traceline`'ı bütün çağrılarda geri sarma yapan bir işleme çevirmeyin: AI görüşü, trigger kontrolü, fizik, yakın dövüş ve projectile hareketi yanlış geçmişte çalışır. Açık bir oyuncu hitscan bağlamı veya yeni, capability ile ilan edilen lag-compensated trace builtin/SDK çağrısı önerilir. Bu işlev tek trace'i sarıp **QC'ye dönmeden restore etmeli**; QC sonra olağan trace sonucunu kullanarak hasar uygular. Geri sarma açıkken tüm silah QC fonksiyonunu çalıştırmak yan etki riski taşır.

Shotgun için merkez ışına göre ön eleme yapıp diğer saçmaları aynı adaylarla test etmek güvenli değildir; merkezden uzak saçmaların hedefleri kaçabilir. İlk entegrasyonda her saçma için aynı hedef zamanda kendi rewind/test/restore sorgusu yapın, hasarı sorgular tamamlanınca birleştirin. İleride bütün saçma konisini kapsayan çoklu-ışın ön elemesi ayrı API olabilir.

### `zero_skel_sv.c` ve geçmiş iskelet pozu

Verilen 0.5.7 dosyası okundu: `ZSV_Pose` şu anda `e->v.frame` ve `ZSV_Time(e)` kullanıyor; zaman `sq_seq/sq_start/sq_valid` özel cache'lerinden geliyor. **Yalnızca origin/frame yazmak geçmiş pozu üretmez.** Sekans değişiminde `ZSV_Time` cache'i şimdiki sv.time ile sıfırlayabilir; restore sonrası animasyon saati de bozulur.

Öneri: entegrasyonda açık zaman alan bir iç `ZSV_PoseAt(e, frame, seq_time)` yolu ekleyin; `zskel_eval_pose(model, frame, seq_time, ...)` ve `zskel_build_matrices` çağrılarını cache'i değiştirmeden yapsın. İsabet sorgusuna `frame/seq_time` açık geçirilsin veya yalnızca lagcomp oturumu boyunca geçerli bir override tablosu kullanılsın. Eski API olağan zamanda çalışmaya devam eder. **`Zero_SkelSvSeq` setter'ını rewind/restore aracı olarak kullanmayın.**

Kaydı alırken `Zero_SkelSvSeqInfo` zamanını doğru sekans başlangıcından alın; model skel değilse frame yine korunur, seq_time=0 olabilir. Restore orijinal canlı frame/faz override'ını geri koymalı/temizlemeli, `sq_start` değiştirilmemeli. Böylece rewind'in “zamanı geriye alma” işlemi animasyon olaylarını tekrar çalıştırmaz.

**Mevcut kesin isabet riski:** 0.5.7 `Zero_SkelSvHitRay`, ray hiçbir OBB'ye değmeyince “en yakın kutuyu” isabet seçen fallback içeriyor; ayrıca ray sonsuz uzunlukta. Bu davranış lagcomp headshot doğrulaması olarak kullanılmamalı. Claude'un entegrasyonunda strict miss=0, sonlu segment/maxdist ve en yakın dünya engeli sınırı olan kesin OBB testi gerekir. Nonuniform scale/shear için mevcut ortogonal OBB varsayımı ayrıca denetlenmeli. Bu görev motor dosyalarını değiştirmedi; risk açıkça raporlandı.

## Bilinen sınırlar

- **Roket/mermi gibi uçan projectile:** uçuşu geriye simüle etmez. Doğma, hareket ve temas bugünün dünyasında kalır; hitscan telafisini uçuş boyunca tekrarlamayın.
- **Patlama yarıçapı:** varsayılan olarak patlama anındaki canlı konumlara hasar. Eski oyuncu konumuyla yarıçapı büyütme/küçültme bu teslimde yoktur.
- **Kapı/platform:** varsayılan hedef geçmişine alınmaz; bugünün dünya engelleri kullanılır. Geçmişte açık olan ama şimdi kapalı kapı, içerisine geri sarılmış hedef ve taşıma/ezilme durumları için oyun politikası gerekir. Bağımsız aktör kutularını taşımak, bağlı rider/pusher fizik durumunu geri sarmaya eşdeğer değildir.
- **T tahmini:** istemcinin görsel smoothing ofseti sunucu hitbox'ına uygulanmaz. Shot zamanını T'nin doğrulanmış komut sırası/zamanından türetin; ACK veya ham msec tek başına saat kimlik doğrulaması değildir.
- **Yeni model/ölçek/bodygroup/skin/blend/controller:** record yalnızca istenen frame/seq_time taşır. Geçmiş pozu etkileyen diğer alanlar zaman içinde değişiyorsa record genişletilmeli; model/ölçek değişiminde en azından forget edilmelidir. Bu teslim “her animasyon özelliğinin geçmişini” tutmaz.
- **Yaşam süresi:** spawn/despawn geçmişini ayrı simüle etmez; canlı eligibility reader ve forget üzerinden yönetilir. Kayıp/eskimiş geçmişte doğru eski konumu icat etmez.
- **Hile doğrulaması:** paket doğrulama, zaman eşleme, RTT ölçümü, ateş hızı/cephane, hedef uygunluğu ve hasar politikası host'tadır. API bütün bu alanları istemciden doğrudan kabul etme izni değildir.

## Test sonuçları ve maliyet

| Test | Sonuç |
|---|---|
| 100 birim/s kutu, 100 ms | İki örnek arasında x=10, tam beklenen eski konum |
| Açı sarması | 350→10 / 359→1 ortası 0 |
| Teleport / animasyon sınırı | Eski/yeni örnek seçimi; iki yer arasında sahte konum yok; farklı sekans fazları karıştırılmaz |
| Maxunlag | 1 saniyelik istek 0,2 saniyeye sınırlandı; gelecek/NaN/negatif zaman girdileri sınandı |
| Ön eleme | 500 uzak varlık hiç taşınmadı; 3 yakın taşındı; shooter hariç |
| Restore | 600 slotun bütün `zlc_record_t` bytes'ı eski hâliyle aynı; yanlış/kısaltılmış caller listesi rollback'i bozmadı |
| Geçmiş taşması | 70 kayıt sonunda en eski tutulan örnek 6; eski istek buna clamp edilir |
| Delete/reuse | Forget sonrası eski geçmiş yok; oturum içinde silinen/reuse edilen slot eski backup ile diriltilmedi |
| Reader | Son geçmiş x=20, gerçek canlı x=70; restore x=70'e döndü |
| T hareketi ile birlikte | Değişmemiş zero_pmove 100 komut üretti; x=100 → 100 ms geçmişte x=90; restore bit-bit aynı |
| Güvenlik sınırları | Hizasız/kısa arena, nested rewind, yetersiz moved kapasitesi, sıfır uzunluk/tanjant ray, bozuk canlı record, stale geçmiş |
| Belirlenimcilik | 10.000 sorgu iki bağımsız arena üzerinde bit-bit aynı; hash `922f83b992916237` |

Yerel optimize MSVC / sahte dünya ölçümü (1000 tekrar ortalaması, saat çözünürlüğü 1 ms):

- **600 varlığı kaydetme: 19 µs / sunucu karesi.**
- **600 varlığı ön eleme + 3'ünü rewind/restore: 75 µs / ateş.**
- **600'ünün hepsini rewind/restore: 78 µs / ateş.**

64 örneklik geçmiş doluyken ölçüldü. Bu rakamlara gerçek BSP relink, OBB/iskelet poz hesabı, QC hasar veya ağ kodu dahil değildir. ASan'ın 79 / 368 / 468 µs sonuçları performans değerlendirmesi için kullanılmamalı. Hash yerel, sıfırlanarak oluşturulmuş record bytes'ı kontrolüdür; farklı platform/derleyici için kalıcı format garantisi değildir.

## Tekrar çalıştırma

Windows: `run_tests.cmd`; bellek denetimi: `run_tests.cmd asan`. Betik bu makinenin VS 2022 Build Tools yolunu kullanır. GCC/Clang: `sh run_tests.sh`, `CC=clang sh run_tests.sh`, veya `make test`; sanitizer için `sh run_tests.sh --sanitize` / `make sanitize`.

Üretim kütüphanesi yalnızca `zero_lagcomp.c` ve başlığıdır; test_support/zero_pmove yalnızca test içindir. Floating point contraction / fast-math kapalı tutulmalı; MSVC testlerinde `/fp:strict`, GCC/Clang betiklerinde `-ffp-contract=off -fno-fast-math` seçilmiştir.

T kaynak kopyalarının SHA-256 değerleri:

- `zero_pmove.c`: `ab221be2ba791b42899b22305f13599e561e4e46833dfc3fcefeac07923b7d3a`
- `zero_pmove.h`: `ba506f8f20fffec116f8bdae1fc3ce090beea29f6acd29a41cd7e48ba0bba9ac`

Bu teslim motora bağlama, protokol değişikliği veya gerçek sunucu/istemci isabet ölçümü içermez; Claude'un entegrasyonu için çekirdek ve sınanmış sözleşme sağlar.
