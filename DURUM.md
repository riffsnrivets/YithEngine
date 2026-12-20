# Yith Engine — durum

Güncelleme: 20 Aralık 2026 (M4b bitti: paketin DLL listesi ve araçsız açılışı kapıda; ikinci bilgisayar denemesi 1.0 sonrası).

- **Sürüm:** Yith Engine 1.0.0-rc (`Quake/zero.h`, `ZERO_ENGINE_VERSION`; `Windows/yith.rc` aynı sürümü yazar, kapı ikisini karşılaştırır)
- **Son yeşil commit:** bu dosyanın son commit'i (`git log -1 DURUM.md`; `kapi` yeşil)
- **Exe:** `yith.exe`. `kapi` yeşilse `zero_engine\yith.exe` yenilenir; `zero.exe` artık üretilmez (klasörde duran eskidir); bütün `.bat` kısayolları onu açar.
- **GitHub:** `riffsnrivets/YithEngine` (eski ad yönlendiriyor; uzak adresin adı `github`).
- **K0:** id Software dosyaları (`zero_test1.bsp/.lit`, `palette.lmp`, eski `quakespasm.pak` ve `.ent` dosyaları) bütün geçmişten çıkarıldı.
  Yedek: `C:\Quake Zero\zero_engine\yedek_k0_oncesi.bundle`. Bilgisayardaki eski dosyalar (705 MB, `mg1` dahil) silindi.

## Kapı

Depo kökünde tek komut: `.\kapi.cmd` (yaklaşık 4,5 dakika; oyun kapalı olmalı, iz testi sırasında oyun penceresi açılır).
Son satır `KAPI YEŞİL` değilse commit yok. Günlükler: `.kapi\*.log`. Ayrıntı: `tools/kapi.py`.

- 64 bit derleme, e1m1 (1422 kare), e1m2 (900 kare) ve `zero_test1` (2000 kare) izi, bütün motorsuz testler, depoda id verisi taraması (`tools/idscan.py`,
  içeriğe bakar; ada değil).
- Belge denetimleri: `tools/api_check.py` (`sdk/LUA_API.md` motorla aynı mı), `tools/maps/fgd_check.py` (TrenchBroom ayarı
  haritalarımızdaki bütün sınıfları tanıyor mu). Lua'ya işlev ya da haritaya sınıf ekleyen, belgeyi de günceller.
- Kimlik denetimi: `tools/kimlik_check.py` motorun metinlerinde, örnek oyunda ve pakette görünen "Quake" ile motorun eski adını arar;
  kapı ayrıca paketin konsol çıktısına bakar. İzinli olanlar gerekçesiyle betiğin içinde.
- Yeni oyun denetimleri: `tools/yeni_oyun_check.py` (araç örneği eksiksiz ve güvenli kopyalıyor mu), `tools/kilavuz_check.py`
  (`sdk/ILK_OYUN.md` yalnız var olan işlevleri ve dosyaları mı anıyor).
- Sekiz madde (`tools/oyun`): örnek oyun iki ayrı çalıştırmada menüden bitişe oynanır; yeni oyun, balta, yerden tabanca, can, ölüm,
  iki bölümün bütünü, kaydet/yükle, bitiş ekranı. Menü ve ilk oda gerçek tuşlarla, geri kalanı `bot.lua` ile. Harita, düşman veya silah
  değişirse `kosu1.txt` / `kosu2.txt` süreleri ve `bot.lua` içindeki yol da değişebilir.
- Paket (`tools/paketle.py`): zip üretilir, içi ve DLL listesi denetlenir, boş bir geçici klasörde yalnız
  Windows'un kendi `PATH`'iyle önce penceresiz, sonra menüden açılır. Ayrıntı aşağıda.
- Duman testi (motor penceresiz, `-dedicated`): `oda1`, `oda2`, `zero_test1` (8 asker) ve LibreQuake'in 41 haritasının hepsi açılıyor mu.
- `zero_test1` izi ve duman testi id verisi kullanmaz (LibreQuake + `sdk/example_lua`). Ayrıntı: `tools/trace/README.md`.
- İzler geçici klasörde koşar; `qzero` içinde hiçbir şey gizlenmez. `id1`, `qzero\maps\e1m2` ve LibreQuake gerekir.
- `--temiz`: baştan derler. `--motorsuz`: yalnız motorsuz testler ve id taraması (GitHub bunu koşar).
- GitHub'da Quake paleti olmadığı için `test_zmdl_build` (14 test) orada atlanır; bu bilgisayarda koşar.
- Kapıda olmayan eski testler: `tools/dsp/test_m_dsp.py`, `tools/sound/soldier/test_soldier_lua.py`
  (depoda olmayan klasörleri arıyorlar).

## Örnek oyun (M2a)

- Dosya düzeni ve ilk değişiklikler (SDK şablonu): `sdk/example_lua/README.md`.
- Yeni oyun: `py -3 tools/yeni_oyun.py <ad>`; adım adım kılavuz `sdk/ILK_OYUN.md`. Kılavuz 20 Aralık 2026'da açılmış paketin üstünde
  bir betikle baştan izlendi: oda derlendi, menüden açıldı; kayıt, yükleme ve `z_lua_reload` sonrası her şey yerindeydi.
  Elle denenmeyenler: TrenchBroom'da çizim ve 7. adımdaki oynanış. Örnekteki satırlar değişirse kılavuz da değişmeli; kapı bunu görmez.
- Göz testi: `zero_engine\play_oda.bat` (LibreQuake ile; oyun klasörünü `full\oda` içine kurar).
- Haritalar: `tools/maps/oda` (`gen_oda.py` yazar, `build_map.cmd` derler). Kurallar: `sdk/example_lua/scripts/server/campaign.lua`;
  içinde `lua_exit` olan her harita bölüm sayılır.
- Bölümler (M2b-1): `oda1` 9 düşman, bir düğme; `oda2` 14 düşman, iki kanatta iki düğme, arena. Üreteç odaları hava kutusu olarak alır,
  duvarları kendi örer. Robot (`robot.lua`, `monster_robot_lua`): yavaş, 120 can, ışığı yanınca tek ağır atış; yana kaçılır.
  Denge ölçüsü: kaçmayan ama iyi nişan alan test oyuncusu (`tools/oyun/bot.lua`) iki bölümü de bitirir, en düşük canı 22.
  Dayanıklılık (19 Aralık 2026): bot iki bölümü 8 tur oynadı, yaklaşık 21 dakika oyun süresi (hızlandırılmış, `god` açık), çökme yok.
- Aydınlatma (M2a-7): odalar M2a-5'teki hâlinde (Emre'nin kararı). Işık haritası motorda 16 birime sabit; daha ince harita yeni bir motor
  özelliği ister. Namlu ışığının sayıları `Quake/r_skel.c` (`Zero_SkelFlushEvents`) içinde: çok geniş yarıçap, kısık renk, sönerek biter.
  Kenar kesmesi `EF_MUZZLEFLASH` ışığından da kalktı (bütün haritaları etkiler, yalnız görüntü). Önce/sonra: `zero_engine\goz_testi\m2a7`.
- Namlu ışığı (M2b-3): yarıçap aynı, renk %40 kısık (askerlerinki de). Üç bakışta ateş anında görüntünün ortalama parlaklığı eskiden
  %56-74 artıyordu, şimdi %36-46. Önce/sonra: `zero_engine\goz_testi\m2b3`.
- Lua'ya eklenenler: `engine.player_set`, `engine.changelevel`, `engine.persisted` + `game.persist`, `z_lua_reload`; ilk harita `z_startmap`.
  Ayrıntı: `sdk/LUA_API.md`.
- Bağımsız inceleme (durum ömrü) yapıldı, 11 bulgu düzeltildi. Kalan iki küçük eksik: `.zls` dosyası silinmiş bir `oda` kaydı yüklenirse
  çıkış yeniden kurulmaz. Çok oyunculuda yuvayı devralan oyuncu, `restart` sonrası eskisinin silahlarını alabilir.
- Silah modelleri ve sesleri artık depoda, kaynak notlarıyla. Tabanca dokusunun kullanılmayan köşesinde Quake 2'den türemiş bir parça vardı;
  depodaki kopyada silindi. `qzero\models\v_pistol.png` eski hâliyle duruyor: dağıtılmamalı.

## Kimlik (M3c)

- Simge, açılış resmi, menü başlığı ve kılavuzun ilk sayfası tek betikten çıkar: `tools/kimlik/ciz.py` (harfler de çizim; yazı tipi yok).
- Açılış ekranı exe'nin içinde (`Quake/zero_splash.c`): en çok 2 saniye, bir tuşla geçilir, `-nosplash` ile hiç çıkmaz (izler böyle koşar).
- LibreQuake'in menü resimlerine tek tek bakıldı: ad yalnız `ttl_main` ve `help0` içinde vardı. İkisinin yerine `sdk/example_lua/gfx` geçer;
  bu klasörü olmayan bir oyun (ör. `qzero`) temel verinin kendi başlığını gösterir.
- id ve QuakeSpasm telif satırları `yith.exe -version` çıktısında ve `THIRD_PARTY.md` içinde.
- Bilerek değişmeyenler: `Zero_` iç adları, `quake.rc` dosya adı (adı konsola yazılmaz), ağ protokolündeki "QUAKE" sözcüğü, TrenchBroom'daki
  oyun adı ("Zero Engine"), LibreQuake'in kendi bölümlerinin bitiş yazıları (`progs.dat`; o bölümler pakette yok).
- Göz testi resimleri: `zero_engine\goz_testi\m3c`.

## Paket (M3a)

- Tek komut: `py -3 tools/paketle.py` → `ciktilar/yith_ornek_1.0.0-rc.zip` (19 MB, git dışında). Kapı da aynı zip'i üretir ve sınar.
- İçinde: `yith.exe`, gereken 9 DLL, `zbase` (LibreQuake'in haritasız, demosuz, müziksiz bölümü), `qzero` (örnek oyun), `LICENSE`,
  `THIRD_PARTY.md`, `OKUBENI.txt`. Motor, yanında `zbase` klasörü varsa `id1` yerine onu kullanır (`Quake/common.c`).
- Denetim: `idscan` artık zip'in içine de bakar ve ikinci bir liste kullanır (`tools/idscan_turetilmis.txt`: 20 türetilmiş canavar modeli,
  eski tabancanın dokusu ve `.mdl`'i). `paketle.py` aynı dosyaları adla da arar.
- `gfx/pop.lmp` pakette yok; motor onu artık aramaz, "kayıtlı Quake" denetimi kalktı. `registered` değişkeni yalnız QuakeC okuduğu için duruyor, hep 1.
- `gfx/palette.lmp` id'ninkiyle birebir aynı ve LibreQuake'ten geldiği gibi kalıyor (Emre, 20 Aralık 2026). Tek istisna bu: gerekçe
  `tools/idscan_istisna.txt` ve `THIRD_PARTY.md` içinde. Listeyi yalnız `paketle.py` okur; depo taramasında istisna yok.
- Temiz kurulumda "hata 0": konsolda hata satırı yok. Zararsız altı satır `tools/kapi.py` içinde tek tek yazılı (`OPTIONAL`).

Bütçe (bot iki bölümü açılmış paketten baştan sona oynadı; basamak başına 350 `z_budget` ölçümü, en yüksek değerler):

- Basamak 2, `oda1`: 8704 / 50000 üçgen, model 1120 / 4000, kemik 26 / 64, doku 256 / 512, görünen dokular 1,1 / 16 MB. Taşma yok.
- Basamak 2, `oda2`: 7970 / 50000 üçgen, model 1120 / 4000, kemik 26 / 64, doku 256 / 512, görünen dokular 1,2 / 16 MB. Taşma yok.
- Basamak 4: sahne sayıları aynı. Bu basamağın sınırı yok, yani burada taşma zaten olamaz.
- Basamak 4 hızı (RTX 3050 Ti, 1920x1200 tam ekran, vsync kapalı): iki bölümde de ortalama yaklaşık 508 kare/sn, en yavaş %1 en az 305,
  en uzun kare 9,5 ms. Ölçüt 60 idi. Araç `tools/oyun/hiz.py` (kapıda değil), ayrıntı `raporlar/m4_hiz.md`.
- Balta modeli 1404 üçgen (ilk oda, balta eldeyken); o da basamak 2'ye sığıyor. İçerik küçültülmedi.

## Temiz Windows (M4, M4b)

- 1.0 maddesi 1: **bu bilgisayarda DLL ve araçsız açılış yeşil; ikinci bilgisayar denemesi 1.0 sonrası** (Fable'ın kararı, kart M4b).
  Windows Sandbox bu sürümde (Home Single Language) yok.
- DLL listesi: `yith.exe` ve paketteki 9 DLL'in istediği her DLL ya pakette ya Windows'un kendisinde. MinGW DLL'i istenmiyor.
  İzinli Windows DLL'leri `tools/paketle.py` içinde (`SYSTEM_DLL`); listede olmayan bir ad kapıyı kırmızı yapar.
- Araçsız açılış: `PATH` yalnız `System32`, `Windows`, `System32\Wbem`. Bir DLL'i silinmiş paket böyle açılmıyor (denendi).
- Görmediği: başka ekran kartı ve sürücüsü, başka Windows sürümü, SmartScreen uyarısı.

## Botun takılması (M4b notu)

- Kapının iki koşusu 3'er kez daha koştu: takılma yok, 8/8. Üç turun durum satırları birebir aynı: kare süresi ve rastgelelik sabit,
  yani bu koşular tekrarlanarak takılma yakalanamaz.
- M4'teki takılma kapıda değil, gerçek zamanlı hız aracındaydı (`tools/oyun/hiz.py`, `oda1`, bir kez). Nedeni hâlâ bilinmiyor; kod değişmedi.
  Yeniden olursa araç botun yerini 5 saniyede bir yazıyor (`ciktilar/hiz/*.log`).

## SDK sınaması (M4)

- Projeyi görmemiş Codex, yalnız `sdk/ILK_OYUN.md` ve `sdk/LUA_API.md` ile `deneme` oyununu açtı; cephane kutusu ve yeni düşman motorda çalışıyor.
  Motor koduna dokunmadı. Kapı onun korumalı alanında koşamıyor (MSYS2 izin hatası); aynı klasörde dışarıdan yeşil. Ayrıntı `raporlar/m4_sdk.md`.
- Bulunan dört eksik kılavuza eklendi. Denenmeyen: 6. adım (TrenchBroom'da oda çizme).
- Codex'in klasörü `C:\Quake Zero\m4_codex` (git worktree, dal `kart/m4-codex`, commit yok); işi bitince `git worktree remove` ile kaldırılabilir.

## Çalışma düzeni

- Codex ve agy gerektiğinde tek seferlik kullanılabilir (Emre, 19 Aralık 2026). İşi kim yazarsa yazsın kabul her zaman kapıdan geçer.

## LibreQuake bulguları (M1a)

- Yeri: `C:\Quake Zero\librequake\v0.09-beta\full\id1` (depoda değil). Motor kod değişikliği gerekmeden açılıyor:
  `yith.exe -basedir "C:\Quake Zero\librequake\v0.09-beta\full"`.
- Denenenler: 7 LibreQuake haritası (`start`, `lq_e0m1`, `lq_e1m1`, `lq_e2m4`, `lq_e4m5`, `lq_end`, `lqdm1`) ve kendi haritalarımız
  (`zero_test1`, `e1m1`, `e1m2`; askerler, silahlar ve jetonlar dahil). Hepsi yüklendi ve çizildi.
- Zararsız eksikler: 5 ses dosyası yok; `default.cfg` başka motorların komutlarını da yazdığı için konsolda "Unknown command" satırları çıkıyor.
- Harita adları farklı (`e1m1` yerine `lq_e1m1`) ve `progs.dat` farklı: id ile kaydedilmiş izler LibreQuake ile karşılaştırılamaz.
- `zero_test1` artık yalnız kendi dokularımızı kullanıyor; derlenmiş hali `sdk/example_lua/maps` içinde.

## Açık kararlar

- Paketteki `qzero` klasörünün adı: M3c kartında yoktu, dokunulmadı.
- `qzero\progs` içindeki 20 `*_lod1/_lod2.mdl`, id modellerinden sadeleştirildi: dağıtılamaz. Özetleri `tools/idscan_turetilmis.txt` içinde.
- GitHub önbelleğinde eski kayıtlar kalabilir; gerekirse GitHub desteğine silme talebi.

## Sıradaki kartlar

- 1.0 sonrası: zip'in başka bir bilgisayarda (hiç geliştirme aracı olmayan Windows) bir kez açılması.
- Öneri: duman testi artık `qzero` istemiyor, GitHub'da da koşabilir.
