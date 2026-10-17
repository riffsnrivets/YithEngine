# Görev Q — İkinci Karakter: Asker (`soldier`) + Ragdoll Verisi (`NOTLAR.md`)

## 1. Teslim Edilen Dosyalar ve Özet

Tüm çalışmalar yalnızca `C:\Quake Zero\zero_engine\team\Q_antigravity\` dizini içinde, telifli hiçbir model/doku veya Half-Life SDK kodu kullanılmadan, sıfırdan prosedürel Blender 5.2 betiğiyle (`--background`) üretilmiş ve doğrulanmıştır:

- **Model ve Yan Dosyalar (`out\models\`)**:
  - `out\models\soldier.iqm` (`219,912` bayt — IQM v2, 3 mesh, 2843 köşe, **1120 üçgen**, 26 kemik, 7 sekans / 104 kare, `+X` ileri yön kuralı)
  - `out\models\soldier.png` (`256×128` RGBA PNG — `C:\Quake Zero\id1\PAK0.PAK` içindeki `gfx/palette.lmp` Quake paletine birebir nicemlenmiş 8 bölgeli piksel-sanatı doku atlası)
  - `out\models\soldier.zsk` (`2,303` bayt — 7 `sequence`, 5 `event`, 2 `attachment`, 12 `hitbox`, 2 `controller`, 1 `bodygroup`, 15 `ragdoll` satırı)
- **Önizleme Görselleri (`out\`)**:
  - `out\soldier_sequences_preview.png` (7 sekansın her birinden birer kare + `bodygroup 0: head_bare` karşılaştırmalı 4×2 etiketli önizleme sayfası; ayrıca `out\preview_1_idle.png` .. `out\preview_8_idle.png` tekil kareleri)
  - `out\soldier_ragdoll_preview.png` (15 ragdoll kapsül/kutusunun asker mesh'i üzerine bindirilmiş Ön 3/4 ve Yan görünüm tel-kafes çizimi)
- **Güncellenen Araçlar**:
  - `zero_export_skel.py`: Blender kemik özel özelliklerinden (`zr_shape`, `zr_radius`, `zr_length`, `zr_mass`, `zr_swing`, `zr_twist_min`, `zr_twist_max`) `.zsk` `ragdoll` satırlarını dışa aktaran ve `mesh_order` ile deterministik bodygroup mesh sırası sağlayan güncel dışa aktarıcı.
  - `iqm_check.py`: IQM v2 + `.zsk` doğrulayıcısına `ragdoll` satırlarının sözdizimi, kemik varlığı, fiziksel sınırları, en yakın ragdoll ata kemiği (`nearest ragdoll ancestor`) zinciri, toplam kütle (`75.0 kg`) ve kapsül hacminin/uzanımının mesh hacmine (`V_ragdoll / V_mesh = 0.99`) yakınlığı kontrolleri eklendi.
  - `create_soldier.py`: Asker iskeletini, 3 mesh'ini, Quake paletli dokusunu, 7 animasyonunu, bağlama noktalarını, isabet kutularını, ragdoll verilerini ve önizleme render'larını üreten Blender betiği.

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
| 5 | `death_back` | 68 | 18 | 15 | Hayır (tekil) | `ACT_DIEBACKWARD` | — |
| 6 | `death_fwd` | 86 | 18 | 15 | Hayır (tekil) | `ACT_DIEFORWARD` | — |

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

## 6. Doğrulama Çıktısı (`iqm_check.py`)

Komut:
```powershell
uv run python iqm_check.py out\models\soldier.iqm
```

Çıktı:
```text
=== IQM v2 + ZSK Validation: soldier.iqm ===
  Version: 2 | Size: 219912 bytes | Meshes: 3 (soldier_body, head_bare, head_helmet) | Verts: 2843 | Tris: 1120
  Bones: 26 | Sequences: 7 | Total Frames: 104 | Frame Channels: 126
  Vertex Weight Sum Range: 255..255 / 255 (1.0, 1.0)
  ZSK Sidecar: 7 sequences, 5 events, 2 attachments, 12 hitboxes, 2 controllers, 1 bodygroups, 15 ragdoll parts
    Attachment 'eyes' (bone 'head'): model_pos=(3.40, 0.00, 51.50)
    Attachment 'muzzle' (bone 'hand_r'): model_pos=(19.50, 3.80, 29.80)
    Ragdoll Summary: 15 parts (root='pelvis'), total_mass=75.0 kg, V_ragdoll=2550.1 vs V_mesh=2581.0 (ratio=0.99)
RESULT: PASS (0 errors)
```
