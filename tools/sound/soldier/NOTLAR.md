# Görev S — Asker Yapay Zekâsı (Lua) ve Sesleri (`NOTLAR.md`)

## 1. Teslim Edilen Dosyalar ve Özet

Tüm çalışmalar yalnızca `C:\Quake Zero\zero_engine\team\S_antigravity\` dizini içinde, hiçbir motor `.exe`'si çalıştırılmadan ve telifsiz prosedürel ses sentezi + Lua 5.4 doğrulamasıyla tamamlanmıştır:

- **Sunucu Lua Betikleri (`scripts\server\`)**:
  - `scripts\server\soldier.lua`: 7 durumlu (`idle`, `patrol`, `alert`, `attack`, `chase`, `pain`, `dead`) asker yapay zekâ modülü, 10 Hz (`0.10 sn`) rastgele faz kaydırmalı düşünme döngüsü, `muzzle` bağlama noktasından 3'lü seri ateş ve mesafeye bağlı isabet düşüşü, isabet bölgesi kuralları (grup 1 kafa tek atış, grup 6/7 bacak yavaşlatma), `hit.dir` yönüne göre `death_fwd` / `death_back` seçimi ve harita başlangıç noktası bulucu (`soldier.find_map_spots`).
  - `scripts\server\main.lua`: Mevcut `coins.lua` jeton kuralını koruyarak `soldier.precache()`, `game.map_start` içinde `info_player_start`'tan uzakta ve oyuncunun ilk görüş alanı dışında zemini olan 2–4 noktaya asker yerleştirme, `game.save()` / `game.load()` kayıt desteği ve `monster_soldier_lua` / `lua_soldier` sınıf kancalarını bağlayan ana sunucu betiği.
  - `scripts\server\coins.lua`: `qzero\scripts\server\coins.lua` ile birebir uyumlu jeton modülü.
- **Ses Dosyaları (`sound\soldier\*.wav` — 11025 Hz, Mono, 16-bit PCM, Quake RIFF WAVE uyumlu)**:
  - `sound\soldier\step1.wav`, `sound\soldier\step2.wav`
  - `sound\soldier\fire.wav`
  - `sound\soldier\pain1.wav`, `sound\soldier\pain2.wav`
  - `sound\soldier\death1.wav`, `sound\soldier\death2.wav`
  - `sound\soldier\alert1.wav`, `sound\soldier\alert2.wav`
- **Üretim ve Doğrulama Araçları**:
  - `generate_sounds.py`: 9 adet telifsiz, Quake 1996 dokusunda asker sesini formant sentezi ve rezonant filtrelerle üreten Python betiği.
  - `test_soldier_lua.py`: Gerçek **Lua 5.4** çalışma zamanı (`lupa.lua54`) üzerinde sözdizimi denetimi, tüm durum geçişleri birim testi ve 16 asker eşzamanlı performans ölçümü (`benchmark`) betiği.

---

## 2. Durum Makinesi (State Machine) Şeması

```mermaid
stateDiagram-v2
    [*] --> idle : soldier.spawn(pos, yaw)\ncan=60, seq="idle"

    idle --> patrol : 1.5-3.5 sn bekleme doldu\nseq="walk"
    patrol --> idle : Devriye noktasına vardı (<=22u)\nveya 3 tik engellendi (seq="idle")

    idle --> alert : Oyuncuyu gördü (can_see)\nalert1/2.wav, 0.4-0.7 sn gecikme
    patrol --> alert : Oyuncuyu gördü (can_see)\nalert1/2.wav, 0.4-0.7 sn gecikme

    alert --> attack : Tepki süresi (0.4-0.7 sn) doldu\nve oyuncu görünür (3'lü seri ateş)
    alert --> chase : Tepki süresi doldu\nama oyuncu siper arkasına geçti

    attack --> chase : 3'lü seri bitti ve görüş kayboldu\nveya mesafe > 950u (seq="run" / "walk")
    chase --> attack : Oyuncu tekrar görünür (can_see)\nve mesafe <= 950u

    chase --> idle : Son görülen noktaya ulaştı (<=28u)\nveya 7.5 sn zaman aşımı

    idle --> pain : Hasar aldı (can > 0, grup != 1)\nseq="pain", pain1/2.wav
    patrol --> pain : Hasar aldı (can > 0, grup != 1)
    alert --> pain : Hasar aldı (can > 0, grup != 1)
    attack --> pain : Hasar aldı (can > 0, grup != 1)
    chase --> pain : Hasar aldı (can > 0, grup != 1)

    pain --> attack : 0.45 sn / seq_info.done bitti\nve hedef görünür
    pain --> chase : 0.45 sn / seq_info.done bitti\nve hedef görünmez

    idle --> dead : Can <= 0 veya Grup 1 (Kafa)\nseq="death_fwd" / "death_back"
    patrol --> dead : Can <= 0 veya Grup 1 (Kafa)
    alert --> dead : Can <= 0 veya Grup 1 (Kafa)
    attack --> dead : Can <= 0 veya Grup 1 (Kafa)
    chase --> dead : Can <= 0 veya Grup 1 (Kafa)
    pain --> dead : Can <= 0 veya Grup 1 (Kafa)
```

### Durumların Davranış Özeti
1. **`idle`**: `"idle"` sekansında nöbet tutar; her `1.4–2.8` saniyede bir rastgele `±55°` açıya dönerek etrafa bakar. Görüş konisi (`~197°` ön açı veya `220` birim yakın çevre) içinde `engine.can_see(id, player)` doğru olursa `alert` durumuna geçer. Bekleme süresi bitince `patrol` durumuna geçer.
2. **`patrol`**: Doğduğu nokta etrafında `engine.trace` ile önceden doğrulanmış 2–3 devriye noktası arasında `"walk"` sekansıyla (`engine.walkmove`) yürür ve `step1.wav` / `step2.wav` ayak seslerini çalar.
3. **`alert`**: Oyuncuyu ilk gördüğü anda `alert1.wav` veya `alert2.wav` çalar ve **`0.40–0.70 sn`** tepki gecikmesi boyunca oyuncuya doğru döner (`last_seen` güncellenir). Süre dolduğunda görüş açıksa `attack`, oyuncu saklandıysa `chase` durumuna geçer.
4. **`attack`**: Olduğu yerde durur, oyuncuya nişan alır (`ang_err <= 28°`) ve **`0.18 sn`** aralıklarla **3'lü seri (`BURST_COUNT = 3`)** ateş açar:
   - Her atışta `"shoot"` sekansı, `engine.muzzleflash(id)` ve `"soldier/fire.wav"` tetiklenir.
   - `engine.attachment(id, "muzzle")` noktasından oyuncuya `engine.trace` atılır.
   - **İsabet**: `engine.damage(target, id, 4..8)` + `engine.effect("blood", hit_pos)`.
   - **Iska**: `engine.effect("gunshot", hit_pos)`.
   - 3'lü seri bittikten sonra `0.60–0.85 sn` nefes/soğuma aralığı bırakır; bu sırada görüş kaybolursa `chase` durumuna geçer.
5. **`chase`**: Görüş kaybedildiğinde oyuncunun son görüldüğü konuma (`last_seen`) doğru `"run"` sekansıyla koşar (`engine.walkmove`; köşe takılmalarında `±42°` bıyık açılarıyla sıyrılır). Ancak **bacaklarından (grup 6 veya 7) vurulmuşsa**, `4.0 sn` boyunca koşamaz ve `"walk"` sekansıyla yavaş yürür.
6. **`pain`**: Hasar aldığında (`pain` soğuma süresi `1.10 sn` dolmuşsa) `"pain"` sekansına girer, `pain1/2.wav` çalar ve `0.45 sn` (veya `engine.seq_info(id).done`) boyunca ateşi/hareketi kesintiye uğrar; ardından doğrudan `attack` veya `chase` durumuna döner.
7. **`dead`**: Can `<= 0` olduğunda veya **Grup 1 (kafa)** vuruşu aldığında tetiklenir:
   - `hit.dir` (merminin gidiş yönü vektörü $\mathbf{D}$) ile askerin baktığı ileri birim vektör $\mathbf{F} = (\cos\text{yaw}, \sin\text{yaw})$ nokta çarpımıyla karşılaştırılır:
     - $\mathbf{F} \cdot \mathbf{D} > 0$ (**arkadan vurulduysa**, mermi askerin baktığı yöne doğru gidiyorsa) $\rightarrow$ **`death_fwd`** (öne yıkılır).
     - $\mathbf{F} \cdot \mathbf{D} \le 0$ (**önden vurulduysa**, mermi askerin yüzüne/göğsüne karşıdan geliyorsa) $\rightarrow$ **`death_back`** (geriye yıkılır).
   - `death1/2.wav` çalınır, `engine.takedamage(id, 0)` ve `SOLID_NOT` ayarlanır; `soldier.zsk` içindeki `event death_back 6 ragdoll` / `event death_fwd 7 ragdoll` olayıyla motor ragdoll fiziğine kendisi geçirir.

---

## 3. Sayısal Parametreler ve Denge Tablosu

| Parametre | Değer | Açıklama |
|---|---|---|
| Çarpışma Kutusu (`mins .. maxs`) | `{-12, -12, 0} .. {12, 12, 52}` | Görev S sözleşmesindeki tam boyut |
| Başlangıç Canı (`SOLDIER_HEALTH`) | `60` | `engine.takedamage(id, 60)` |
| Karar Sıklığı (`THINK_DT`) | `0.10 sn` (10 Hz) | İlk `think` `0.01 .. 0.11 sn` arası rastgele kaydırılır |
| Devriye Yürüme Hızı (`WALK_STEP`) | `7.5 birim / tik` (`75 u/sn`) | `patrol` durumunda `"walk"` sekansı |
| Takip Koşma Hızı (`RUN_STEP`) | `15.0 birim / tik` (`150 u/sn`) | `chase` durumunda `"run"` sekansı |
| Yaralı Bacak Hızı (`SLOW_WALK_STEP`) | `4.8 birim / tik` (`48 u/sn`) | Grup 6/7 bacak vuruşundan sonra `4.0 sn` boyunca koşamaz (`"walk"`) |
| Tepki Gecikmesi (`REACT_MIN..MAX`) | `0.40 .. 0.70 sn` | `alert` durumunda ilk ateş öncesi gecikme |
| Saldırı Serisi (`BURST_COUNT`) | `3 atış` (`0.18 sn` arayla) | Seri sonrası `0.60 .. 0.85 sn` bekleme |
| Mermi Hasarı | `4 .. 8` | Her isabetli mermi için `engine.damage(target, id, dmg)` |
| Mesafeye Göre İsabet (`hit_prob`) | `%88 -> %18` (`100u -> 950u`) | `clamp(0.88 - (dist / 950) * 0.66, 0.18, 0.88)`: `100u`'da `%81`, `300u`'da `%67`, `600u`'da `%46`, `900u`'da `%25` |
| Kafa Vuruşu (`hit.group == 1`) | **Anında Ölüm** | Canı ne olursa olsun anında `dead` durumuna geçirir |
| Harita Yerleştirme (`find_map_spots`) | `2 .. 4 asker` | `info_player_start`'tan $\ge 240$ birim uzakta, zemini ve 52 birim tavan boşluğu olan, oyuncunun ilk görüşünde olmayan noktalar |

---

## 4. Ses Dosyaları (`sound/soldier/*.wav`)

Tüm sesler `generate_sounds.py` ile telifsiz olarak sentezlenmiş olup **11025 Hz, Mono, 16-bit PCM** (standart 44-bayt RIFF WAVE başlığı) biçimindedir:

| Dosya | Örnekleme | Kanal / Bit | Süre | Boyut | Kullanıldığı Durum / Olay |
|---|---:|---|---:|---:|---|
| `sound/soldier/step1.wav` | 11025 Hz | Mono, 16-bit | 0.16 sn | 3,572 B | `patrol` ve `chase` yürüyüş/koşu sol adım |
| `sound/soldier/step2.wav` | 11025 Hz | Mono, 16-bit | 0.16 sn | 3,572 B | `patrol` ve `chase` yürüyüş/koşu sağ adım |
| `sound/soldier/fire.wav` | 11025 Hz | Mono, 16-bit | 0.28 sn | 6,218 B | `attack` 3'lü seri tüfek atışı (kanal 1) |
| `sound/soldier/pain1.wav` | 11025 Hz | Mono, 16-bit | 0.33 sn | 7,320 B | `pain` hasar alma tepkisi 1 (kanal 2) |
| `sound/soldier/pain2.wav` | 11025 Hz | Mono, 16-bit | 0.36 sn | 7,982 B | `pain` hasar alma tepkisi 2 (kanal 2) |
| `sound/soldier/death1.wav` | 11025 Hz | Mono, 16-bit | 0.68 sn | 15,038 B | `dead` ölüm sesi 1 (kanal 2) |
| `sound/soldier/death2.wav` | 11025 Hz | Mono, 16-bit | 0.74 sn | 16,360 B | `dead` ölüm sesi 2 (kanal 2) |
| `sound/soldier/alert1.wav` | 11025 Hz | Mono, 16-bit | 0.42 sn | 9,304 B | `alert` oyuncuyu görme uyarısı 1 (kanal 2) |
| `sound/soldier/alert2.wav` | 11025 Hz | Mono, 16-bit | 0.38 sn | 8,422 B | `alert` oyuncuyu görme uyarısı 2 (kanal 2) |

---

## 5. Lua 5.4 Sözdizimi Denetimi ve 16 Asker Performans Ölçümü

Komut:
```powershell
uv run --with lupa python test_soldier_lua.py
```

Çıktı:
```text
lua: 5 tokens, 4 soldiers spawned on e1m1
[SYNTAX PASS] coins.lua (1528 bytes)
[SYNTAX PASS] soldier.lua (30036 bytes)
[SYNTAX PASS] main.lua (3399 bytes)
[PASS] game.precache precached models/soldier.iqm and all 9 soldier/*.wav files
[PASS] game.map_start spawned 4 soldiers far from info_player_start and 5 tokens
[PASS] soldier.spawn created entity #12 in 'idle' state with health=60, size={-12,-12,0}..{12,12,52}
[PASS] Idle -> Patrol transition verified (current state='patrol', anim='walk')
[PASS] Patrol -> Alert transition verified (0.4-0.7s reaction delay started, alert sound played)
[PASS] Alert -> Attack 3-round burst verified (3 shots fired from muzzle attachment)
[PASS] Attack -> Chase ('run' toward last_seen) verified when line-of-sight is lost
[PASS] Damage -> Pain ('pain' sequence + pain sound) verified
[PASS] Leg shot penalty (group 6/7) verified: soldier slowed to 'walk' and cannot run during chase
[PASS] Headshot (group 1) instant kill from 60 HP + front hit -> 'death_back' verified
[PASS] Back hit death direction -> 'death_fwd' verified
[BENCHMARK] 16 soldiers simultaneous Lua time: avg_server_tick=0.0293 ms, all_16_think_at_once=0.0638 ms (Target <= 0.3000 ms)
```

- **Performans Özeti**:
  - 16 asker aynı anda sahnedeyken faz kaydırmalı ortalama sunucu karesi maliyeti: **`0.0293 ms`**
  - 16 askerin tamamı aynı karede `think` çalıştırdığında dahi toplam süre: **`0.0638 ms`** (`0.30 ms` bütçesinin ~5 kat altında).

---

## 6. Claude İçin Entegrasyon ve Test Adımları

1. **Dosyaları Kopyalama**:
   - `team\S_antigravity\scripts\server\soldier.lua` ve `team\S_antigravity\scripts\server\main.lua` dosyalarını `C:\Quake Zero\qzero\scripts\server\` altına kopyala.
   - `team\S_antigravity\sound\soldier\*.wav` (9 dosya) klasörünü `C:\Quake Zero\qzero\sound\soldier\` altına kopyala.
   - `team\Q_antigravity\out\models\soldier.iqm`, `soldier.png`, `soldier.zsk` dosyalarının `C:\Quake Zero\qzero\models\` altında olduğundan emin ol.
2. **Oyun İçi Doğrulama**:
   - Herhangi bir haritayı (`map start` veya `map e1m1`) başlat; konsolda `lua: 5 tokens, <2..4> soldiers spawned on <map>` satırını doğrula.
   - Başlangıç noktasında jetonların döndüğünü, biraz ilerleyince koridor/oda köşelerinde askerlerin `idle` $\leftrightarrow$ `patrol` (`walk` + ayak sesi) yaptığını gör.
   - Askerin görüş alanına girince `alert1/2.wav` sesiyle 0.4–0.7 sn sana dönüp ardından namlu aleviyle (`muzzleflash` + `fire.wav`) 3'lü seri ateş açtığını, ıskalarda duvarda `gunshot` efekti çıktığını doğrula.
   - Duvar arkasına saklandığında askerin son görülen noktaya `"run"` sekansıyla koştuğunu (`chase`) gözlemle.
   - Askere bacağından (grup 6/7) ateş ettiğinde `pain` sekansına girip sonrasında koşamadığını (`walk` ile yavaş yürüdüğünü); kafadan (grup 1) vurduğunda ise tek atışta öldüğünü ve önden vurulunca `death_back`, arkadan vurulunca `death_fwd` sekansıyla başlayıp ragdoll fiziğine geçtiğini doğrula.
   - `z_lua` konsol komutuyla Lua bellek ve kare süresini kontrol et.
