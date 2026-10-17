# Görev Q — İkinci Karakter: Asker (`soldier`) + Ragdoll Verisi (`NOTLAR.md`)

## 1. Teslim Edilen Dosyalar ve Özet

Tüm çalışmalar yalnızca `C:\Quake Zero\zero_engine\team\Q_antigravity\` dizini içinde, telifli hiçbir model/doku veya Half-Life SDK kodu kullanılmadan, sıfırdan prosedürel Blender 5.2 betiğiyle (`--background`) üretilmiş ve doğrulanmıştır:

- **Model ve Yan Dosyalar (`out\models\`)**:
  - `out\models\soldier.iqm` (`219,704` bayt — IQM v2, 3 mesh, 2843 köşe, **1120 üçgen**, 26 kemik, 7 sekans / 104 kare, `+X` ileri yön kuralı)
  - `out\models\soldier.png` (`256×128` RGBA PNG — `C:\Quake Zero\id1\PAK0.PAK` içindeki `gfx/palette.lmp` Quake paletine birebir nicemlenmiş 8 bölgeli piksel-sanatı doku atlası)
  - `out\models\soldier.zsk` (`2,356` bayt — 7 `sequence`, 7 `event`, 2 `attachment`, 12 `hitbox`, 2 `controller`, 1 `bodygroup`, 15 `ragdoll` satırı)
- **Önizleme Görselleri (`out\`)**:
  - `out\soldier_sequences_preview.png` (7 sekansın her birinden birer kare + `bodygroup 0: head_bare` karşılaştırmalı 4×2 etiketli önizleme sayfası; **yürüme (`out\preview_2_walk.png`) ve koşma (`out\preview_3_run.png`) kareleri diz bükülme yönünü net göstermek için tam yandan (`-Y` yan görünüm)** render edilmiştir)
  - `out\soldier_ragdoll_preview.png` (15 ragdoll kapsül/kutusunun asker mesh'i üzerine bindirilmiş Ön 3/4 ve Yan görünüm tel-kafes çizimi)
- **Güncellenen Araçlar**:
  - `zero_export_skel.py`: Blender kemik özel özelliklerinden (`zr_shape`, `zr_radius`, `zr_length`, `zr_mass`, `zr_swing`, `zr_twist_min`, `zr_twist_max`) `.zsk` `ragdoll` satırlarını dışa aktaran ve `mesh_order` ile deterministik bodygroup mesh sırası sağlayan güncel dışa aktarıcı.
  - `iqm_check.py`: IQM v2 + `.zsk` doğrulayıcısına `ragdoll` satırlarının sözdizimi/hacim kontrollerinin yanı sıra **Görev Q2 kapsamında tüm sekans ve karelerde ileri kinematik (FK) çözümüyle diz ve dirsek bükülme yönü testi (`Hinge Check`)** eklendi.
  - `create_soldier.py`: Asker iskeletini, 3 mesh'ini, Quake paletli dokusunu, 7 animasyonunu (düzeltilmiş diz/dirsek menteşe yönleri ve `death_back`/`death_fwd` ragdoll devralma olaylarıyla), bağlama noktalarını, isabet kutularını, ragdoll verilerini ve yandan görünüm önizleme render'larını üreten Blender betiği.

---

## 2. İskelet Hiyerarşisi (26 Kemik, `parent < child`)

Blender'da `-Y` ileri bakacak şekilde kurulan iskelet, `zero_export_skel.py --forward-axis -Y` dönüşümüyle Quake koordinat sistemine (**`+X` ileri, `+Y` sol/sağ, `+Z` yukarı**) aktarılmıştır:

| İndeks | Kemik Adı | Ebeveyn İndeksi | Ebeveyn Adı | Quake Bind Başlangıç `(X, Y, Z)` | Rol / Açıklama |
|---:|---|---:|---|---|---|
| 0 | `pelvis` | -1 | *(kök)* | `(0.00, 0.00, 28.00)` | Kök kemik (kalça / kemer) |
| 1 | `spine` | 0 | `pelvis` | `(0.00, 0.00, 32.00)` | Alt omurga / karın (`controller 1 pitch`) |
| 2 | `spine1` | 1 | `spine` | `(0.00, 0.00, 36.50)` | Orta omurga |
| 3 | `spine2` | 2 | `spine1` | `(0.00, 0.00, 41.00)` | Üst göğüs / omuz kökü |
| 4 | `backpack` | 3 | `spine2` | `(-3.80, 0.00, 39.00)` | Taktik sırt çantası kemiği |
| 5 | `clavicle_l` | 3 | `spine2` | `(0.00, -1.80, 44.50)` | Sol köprücük kemiği (Kol 1/4) |
| 6 | `upperarm_l` | 5 | `clavicle_l` | `(0.00, -6.20, 44.50)` | Sol üst kol (Kol 2/4) |
| 7 | `forearm_l` | 6 | `upperarm_l` | `(1.20, -6.80, 36.00)` | Sol ön kol (Kol 3/4) |
| 8 | `hand_l` | 7 | `forearm_l` | `(7.20, -4.20, 31.50)` | Sol el (Kol 4/4) |
| 9 | `thumb_l` | 8 | `hand_l` | `(8.20, -3.20, 31.50)` | Sol başparmak |
| 10 | `clavicle_r` | 3 | `spine2` | `(0.00, 1.80, 44.50)` | Sağ köprücük kemiği (Kol 1/4) |
| 11 | `upperarm_r` | 10 | `clavicle_r` | `(0.00, 6.20, 44.50)` | Sağ üst kol (Kol 2/4) |
| 12 | `forearm_r` | 11 | `upperarm_r` | `(0.80, 6.60, 36.00)` | Sağ ön kol (Kol 3/4) |
| 13 | `hand_r` | 12 | `forearm_r` | `(6.20, 4.40, 31.00)` | Sağ el (Kol 4/4, `muzzle` ebeveyni) |
| 14 | `thumb_r` | 13 | `hand_r` | `(7.20, 3.60, 31.00)` | Sağ başparmak |
| 15 | `weapon_r` | 13 | `hand_r` | `(6.50, 3.80, 30.20)` | Piyade tüfeği gövde kemiği |
| 16 | `neck` | 3 | `spine2` | `(0.00, 0.00, 46.00)` | Boyun (`controller 0 yaw`) |
| 17 | `head` | 16 | `neck` | `(0.00, 0.00, 48.50)` | Baş (`eyes` ebeveyni) |
| 18 | `thigh_l` | 0 | `pelvis` | `(0.00, -3.30, 28.00)` | Sol uyluk (Bacak 1/4) |
| 19 | `calf_l` | 18 | `thigh_l` | `(0.40, -3.50, 15.00)` | Sol baldır (Bacak 2/4) |
| 20 | `foot_l` | 19 | `calf_l` | `(-0.40, -3.50, 3.20)` | Sol ayak / postal (Bacak 3/4) |
| 21 | `toe_l` | 20 | `foot_l` | `(4.20, -3.50, 1.20)` | Sol ayak ucu (Bacak 4/4) |
| 22 | `thigh_r` | 0 | `pelvis` | `(0.00, 3.30, 28.00)` | Sağ uyluk (Bacak 1/4) |
| 23 | `calf_r` | 22 | `thigh_r` | `(0.40, 3.50, 15.00)` | Sağ baldır (Bacak 2/4) |
| 24 | `foot_r` | 23 | `calf_r` | `(-0.40, 3.50, 3.20)` | Sağ ayak / postal (Bacak 3/4) |
| 25 | `toe_r` | 24 | `foot_r` | `(4.20, 3.50, 1.20)` | Sağ ayak ucu (Bacak 4/4) |

---

## 3. Mesh, Bodygroup, Bağlama Noktaları, İsabet Kutuları ve Denetleyiciler

### 3.1. Mesh ve Bodygroup Yapısı (Toplam 1120 Üçgen)
- `soldier_body` (816 üçgen): Gövde zırhı, kemer keseleri, sırt çantası, kollar, eller, bacaklar, postallar ve piyade tüfeği.
- `head_bare` (128 üçgen): `bodygroup head` seçeneği `0` — kasksız çıplak baş (bandana ve kısa saçlı kafa).
- `head_helmet` (176 üçgen): `bodygroup head` seçeneği `1` — vizörlü çelik askeri kasklı baş.
- `.zsk` tanımı:
  ```text
  bodygroup head head_bare head_helmet
  ```

### 3.2. Bağlama Noktaları (`attachment`)
Her iki bağlama noktası da Quake dünya uzayında modelin önünde (`+X > 0`) yer almaktadır:
- `muzzle` (`hand_r` üzerinde, tüfek namlu ucu): Quake model uzayı konumu **`(19.50, 3.80, 29.80)`** (`+X = +19.50 > 0`)
- `eyes` (`head` üzerinde, göz hizası): Quake model uzayı konumu **`(3.40, 0.00, 51.50)`** (`+X = +3.40 > 0`)

### 3.3. Denetleyiciler (`controller`)
- `controller 0 neck yaw -60 60` (Baş/boyun sağa-sola bakış)
- `controller 1 spine pitch -30 30` (Üst gövde yukarı-aşağı eğim)

### 3.4. İsabet Kutuları (`hitbox`, Grup 1..7)
- **Grup 1 (Baş)**: `head`
- **Grup 2 (Göğüs)**: `spine2`
- **Grup 3 (Karın / Kalça)**: `spine`, `pelvis`
- **Grup 4 (Sol Kol)**: `upperarm_l`, `forearm_l`
- **Grup 5 (Sağ Kol)**: `upperarm_r`, `forearm_r`
- **Grup 6 (Sol Bacak)**: `thigh_l`, `calf_l`
- **Grup 7 (Sağ Bacak)**: `thigh_r`, `calf_r`

---

## 4. Animasyon Sekansları ve Olaylar (7 Sekans @ 15 FPS, Toplam 104 Kare)

| Sıra | Sekans Adı | Başlangıç Karesi | Kare Sayısı | FPS | Döngü (`loop`) | Aktivite (`activity`) | Olaylar (`event`) |
|---:|---|---:|---:|---:|---|---|---|
| 0 | `idle` | 0 | 20 | 15 | Evet (`loop`) | `ACT_IDLE` | — |
| 1 | `walk` | 20 | 16 | 15 | Evet (`loop`) | `ACT_WALK` | Kare 4: `footstep left`, Kare 12: `footstep right` |
| 2 | `run` | 36 | 12 | 15 | Evet (`loop`) | `ACT_RUN` | Kare 3: `footstep left`, Kare 9: `footstep right` |
| 3 | `shoot` | 48 | 10 | 15 | Hayır (tekil) | `ACT_RANGE_ATTACK1` | Kare 1: `muzzleflash` |
| 4 | `pain` | 58 | 10 | 15 | Hayır (tekil) | `ACT_SMALL_FLINCH` | — |
| 5 | `death_back` | 68 | 18 | 15 | Hayır (tekil) | `ACT_DIEBACKWARD` | **Kare 6: `ragdoll`** (%35.3 — dengeyi kaybettiği an) |
| 6 | `death_fwd` | 86 | 18 | 15 | Hayır (tekil) | `ACT_DIEFORWARD` | **Kare 7: `ragdoll`** (%41.2 — dizlerin çözülüp öne devrildiği an) |

---

## 5. Ragdoll Tasarımı, Kütle Dağılımı ve Tek Yönlü Menteşe (Hinge) Kuralı

### 5.1. `.zsk` Ragdoll Satır Biçimi
```text
ragdoll <bone> <capsule|sphere|box> <radius> <length> <mass> <swing_deg> <twist_min> <twist_max>
```
- Kapsül (`capsule`), ilgili kemiğin başlangıç noktasından (`head`) çocuk kemiğe (`parent -> child` yön vektörü boyunca) doğru uzanır; `length` düz silindir bölümünün uzunluğu, `radius` ise yarıçaptır (toplam uçtan uca kapsül boyu $= \text{length} + 2 \cdot \text{radius}$).
- Eklem (`joint`), iskelet ağacında yukarı doğru çıkarken **ragdoll olarak işaretlenmiş en yakın ata kemiğe** (`nearest ragdoll ancestor`) bağlanır. Örneğin `clavicle_l` ragdoll parçası olmadığı için `upperarm_l` doğrudan `spine2` parçasına bağlanır; benzer şekilde `spine` ve `spine1` atlanarak `spine2` doğrudan `pelvis` kök parçasına bağlanır.

### 5.2. Tek Yönlü Menteşe (Diz ve Dirsek) Açı Kuralı
- **Çok eksenli küresel/koni eklemler** (omuz `upperarm_l/r`, kalça `thigh_l/r`, boyun `head`, bel `spine2`, bilek `hand_l/r`, ayak bileği `foot_l/r`) için `swing_deg` ($30^\circ\text{--}80^\circ$) kemik ekseni etrafındaki konik salınım yarı-açısını, `twist_min..twist_max` ise eksenel burulma sınırlarını belirler.
- **Tek eksenli menteşe (hinge) eklemler** olan **dirsek (`forearm_l/r`)** ve **diz (`calf_l/r`)** için:
  - Yanal/konik salınım (`swing_deg`) yalnızca **`5` derece** (fizik çözücüde sayısal kilitlenmeyi önleyen çok dar tolerans) olarak sınırlandırılmıştır.
  - Asıl tek yönlü katlanma açısı `twist_min .. twist_max` aralığında tanımlanmıştır (`0` = tam açık/düz uzuv, pozitif açı = anatomik katlanma yönü):
    - **Dirsek (`forearm_l`, `forearm_r`)**: `swing = 5`, `twist = 0 .. 145` (geriye ters bükülmez, ileri/yukarı $145^\circ$ kapanır).
    - **Diz (`calf_l`, `calf_r`)**: `swing = 5`, `twist = 0 .. 140` (öne ters bükülmez, arkaya $140^\circ$ bükülür).

### 5.3. 15 Ragdoll Parçası ve Kütle/Hacim Tablosu (Toplam Kütle = 75.0 kg)

| # | Kemik (`bone`) | En Yakın Ragdoll Ata | Şekil (`shape`) | Yarıçap (`r`) | Uzunluk (`L`) | Kütle (`kg`) | Kütle Payı | `swing_deg` | `twist_min .. twist_max` | Analitik Hacim ($\text{birim}^3$) |
|---:|---|---|---|---:|---:|---:|---:|---:|---|---:|
| 1 | `pelvis` | *(kök / yok)* | `capsule` | 3.80 | 3.50 | **12.0** | %16.0 | `0` | `0 .. 0` | 388.6 |
| 2 | `spine2` | `pelvis` | `capsule` | 4.40 | 7.50 | **24.0** | %32.0 | `30` | `-25 .. 25` | 813.0 |
| 3 | `head` | `spine2` | `capsule` | 2.90 | 2.60 | **5.0** | %6.7 | `40` | `-50 .. 50` | 170.9 |
| 4 | `upperarm_l` | `spine2` | `capsule` | 1.75 | 6.00 | **2.2** | %2.9 | `80` | `-45 .. 60` | 80.2 |
| 5 | `forearm_l` | `upperarm_l` | `capsule` | 1.50 | 5.50 | **1.3** | %1.7 | `5` | `0 .. 145` | 53.0 |
| 6 | `hand_l` | `forearm_l` | `capsule` | 1.25 | 2.00 | **0.6** | %0.8 | `35` | `-25 .. 25` | 18.0 |
| 7 | `upperarm_r` | `spine2` | `capsule` | 1.75 | 6.00 | **2.2** | %2.9 | `80` | `-45 .. 60` | 80.2 |
| 8 | `forearm_r` | `upperarm_r` | `capsule` | 1.50 | 5.50 | **1.3** | %1.7 | `5` | `0 .. 145` | 53.0 |
| 9 | `hand_r` | `forearm_r` | `capsule` | 1.25 | 2.00 | **0.6** | %0.8 | `35` | `-25 .. 25` | 18.0 |
| 10 | `thigh_l` | `pelvis` | `capsule` | 2.55 | 8.00 | **7.8** | %10.4 | `65` | `-30 .. 35` | 232.8 |
| 11 | `calf_l` | `thigh_l` | `capsule` | 2.05 | 7.50 | **3.9** | %5.2 | `5` | `0 .. 140` | 135.1 |
| 12 | `foot_l` | `calf_l` | `box` | 1.60 | 3.60 | **1.2** | %1.6 | `30` | `-20 .. 35` | 69.6 |
| 13 | `thigh_r` | `pelvis` | `capsule` | 2.55 | 8.00 | **7.8** | %10.4 | `65` | `-30 .. 35` | 232.8 |
| 14 | `calf_r` | `thigh_r` | `capsule` | 2.05 | 7.50 | **3.9** | %5.2 | `5` | `0 .. 140` | 135.1 |
| 15 | `foot_r` | `calf_r` | `box` | 1.60 | 3.60 | **1.2** | %1.6 | `30` | `-20 .. 35` | 69.6 |
| **Toplam** | **15 Parça** | `pelvis` kök | 13 `capsule` + 2 `box` | — | — | **75.0 kg** | **%100.0** | — | — | **2550.1 $\text{birim}^3$** |

- **Kapsül vs. Mesh Hacim Uyumu**:
  - Aktif karakter mesh hacmi (`soldier_body` + `head_bare`): **$2581.0\text{ birim}^3$**
  - 15 ragdoll parçasının toplam analitik hacmi: **$2550.1\text{ birim}^3$**
  - Hacim oranı (`V_ragdoll / V_mesh`): **`0.99`** (%98.8 örtüşme).

---

## 6. Görev Q2 — Animasyon Düzeltmeleri (Diz/Dirsek Menteşe Yönü ve Ragdoll Devralma Olayı)

### 6.1. Kök Neden ve Diz/Dirsek Menteşe Yönü Düzeltmesi (`create_soldier.py`)
- **Kök Neden**: `SoldierArmature` bind pozunda `thigh_l/r` kemikleri dizde hafifçe öne (`Blender -Y`, $\Delta y = -0.4$) eğimli iken `calf_l/r` kemikleri ayak bileğine doğru arkaya (`Blender +Y`, $\Delta y = +0.8$) eğimlidir. Blender'ın `roll = 0` yerel eksen atamasında bu eğim farkı nedeniyle `thigh_l/r` ve `calf_l/r` kemiklerinin yerel $+X$ dönüş eksenleri zıt yönlüdür:
  - `thigh_l/r` üzerinde `rx_deg < 0` dizi **öne (`Quake +X`)** kaldırır, `rx_deg > 0` uyluğu **geriye (`Quake -X`)** savurur.
  - `calf_l/r` üzerinde **`rx_deg > 0`** alt bacağı **geriye (`Quake -X`)** büker; negatif açı ise dizi ters (öne) kırar.
- **Uygulanan Düzeltme**:
  - Tüm sekanslarda (`idle`, `walk`, `run`, `shoot`, `pain`, `death_back`, `death_fwd`) `calf_l` ve `calf_r` yerel $X$ açıları pozitif (`rx_deg > 0`) olacak şekilde düzeltildi:
    - `walk`: Duruş fazında hafif doğal bükülme, kalkış/salınım fazında $45.2^\circ$'ye kadar arkaya bükülme (`knee=13.7..45.2 deg`).
    - `run`: İtki ve topuk çekiş fazında $75.7^\circ$'ye kadar belirgin arkaya katlanma (`knee=21.7..75.7 deg`).
    - `pain`, `death_back`, `death_fwd`: Sarsılma ve dizlerin çözülmesi esnasında alt bacak yalnızca geriye katlanır (`5.7..64.2 deg`).
  - `death_back` ve `death_fwd` sekanslarındaki `forearm_l` ve `forearm_r` kemiklerinde dirseği ters (geriye) açan pozitif `rx_deg` değerleri kaldırıldı; tüm sekanslarda dirsekler yalnızca ileri/yukarı (`rx_deg <= 0`, toplam bükülme `45.6..55.1 deg`) bükülmektedir.

### 6.2. `iqm_check.py` Otomatik Diz ve Dirsek Menteşe Testi (`Hinge Check`)
`iqm_check.py` içine tüm sekans ve karelerin (104 kare) tam ileri kinematik (FK) kemik matrislerini çözen otomatik bir geometrik doğrulayıcı eklendi:
- **Diz Testi (`thigh -> calf -> foot`)**:
  - Her karede sol/sağ kalça vektörü $\mathbf{R}_{\text{hip}} = \text{normalize}(\mathbf{H}_r - \mathbf{H}_l)$ ve uyluk birim vektörü $\mathbf{u}_{\text{thigh}} = \text{normalize}(\mathbf{K} - \mathbf{H})$ hesaplanır.
  - Uyluğa dik ileri (diz kapağı) normali $\mathbf{n}_{\text{fwd}} = \text{normalize}(\mathbf{u}_{\text{thigh}} \times \mathbf{R}_{\text{hip}})$ olarak bulunur.
  - Ayak bileğinin (`foot_l/r`) kalça$\rightarrow$diz doğrultusuna göre ileri ofseti $(\mathbf{A} - \mathbf{K}) \cdot \mathbf{n}_{\text{fwd}}$ ölçülür. Ayak bileği kalça$\rightarrow$diz çizgisinin önüne geçerse (`forward_offset > 0.05`) ilgili sekans ve kare hatalı (`bad_knee_frames`) olarak raporlanır.
- **Dirsek Testi (`upperarm -> forearm -> hand`)**:
  - Üst kol ($\mathbf{u}_{\text{upper}}$) ve ön kol ($\mathbf{u}_{\text{fore}}$) vektörleri arasındaki bükülme açısı ile ön kolun omuz eksenine göre ileri/yukarı katlanma yönü kontrol edilir; ters bükülme (hiperekstansiyon) tespit edilen kareler `bad_elbow_frames` listesinde raporlanır.
- Eski modelde 103 hatalı diz karesi ve 13 hatalı dirsek karesi yakalayan bu test, düzeltilmiş `soldier.iqm` üzerinde **`bad_knee_frames=0, bad_elbow_frames=0`** ile geçmektedir.

### 6.3. Ölüm Sekanslarında `ragdoll` Devralma Olayı (`death_back` ve `death_fwd`)
Motorun hibrit ölüm sistemi (animasyon $\rightarrow$ fiziksel ragdoll devralma + kas tonusu hedef pozu) için her iki ölüm sekansı 3 aşamalı olarak yeniden kurgulandı ve `.zsk` olayları eklendi:
1. **Darbe Tepkisi (Kare 0..3)**: Göğse/sırta mermi darbesiyle gövde ve baş sarsılır, omuzlar savrulur.
2. **Dizlerin Çözülmesi ve Dengenin Kaybedilmesi — Ragdoll Devralma Anı**:
   - `event death_back 6 ragdoll` (18 karelik sekansın **6. karesi**, `%35.3`): Dizler bükülüp gövde geriye devrilirken denge tamamen kaybolur.
   - `event death_fwd 7 ragdoll` (18 karelik sekansın **7. karesi**, `%41.2`): Dizler bükülüp asker öne doğru kapaklanmaya başlarken fizik devreye girer.
3. **Yerde Son Duruş / Kas Tonusu Hedefi (Kare 12..17)**: Ragdoll fiziğinin ilk ~0.3 saniye boyunca kas tonusu hedefi olarak kullandığı doğal yerde yatış pozu.

---

## 7. Doğrulama Çıktısı (`iqm_check.py`)

Komut:
```powershell
uv run python iqm_check.py out\models\soldier.iqm
```

Çıktı:
```text
=== IQM v2 + ZSK Validation: soldier.iqm ===
  Version: 2 | Size: 219704 bytes | Meshes: 3 (soldier_body, head_bare, head_helmet) | Verts: 2843 | Tris: 1120
  Bones: 26 | Sequences: 7 | Total Frames: 104 | Frame Channels: 125
  Vertex Weight Sum Range: 255..255 / 255 (1.0, 1.0)
  ZSK Sidecar: 7 sequences, 7 events, 2 attachments, 12 hitboxes, 2 controllers, 1 bodygroups, 15 ragdoll parts
    Attachment 'eyes' (bone 'head'): model_pos=(3.40, 0.00, 51.50)
    Attachment 'muzzle' (bone 'hand_r'): model_pos=(19.50, 3.80, 29.80)
    Ragdoll Summary: 15 parts (root='pelvis'), total_mass=75.0 kg, V_ragdoll=2550.1 vs V_mesh=2581.0 (ratio=0.99)
  Hinge Check (Knee/Elbow): bad_knee_frames=0, bad_elbow_frames=0
    Seq 'idle': knee=5.7..5.7 deg, elbow=45.6..50.0 deg
    Seq 'walk': knee=13.7..45.2 deg, elbow=45.6..50.0 deg
    Seq 'run': knee=21.7..75.7 deg, elbow=45.6..50.0 deg
    Seq 'shoot': knee=5.7..11.7 deg, elbow=45.6..52.3 deg
    Seq 'pain': knee=5.7..29.3 deg, elbow=45.6..53.7 deg
    Seq 'death_back': knee=5.7..51.4 deg, elbow=45.6..55.1 deg
    Seq 'death_fwd': knee=5.7..64.2 deg, elbow=45.6..54.6 deg
RESULT: PASS (0 errors)
```

