# gorev-010 yönetici düzeltmesi (29 Ekim 2026, Emre onayıyla)

Görev tur sınırında (2/2) "takıldı". Kalan maddeler küçük ve çoğu görev tanımından kaynaklıydı; yeni Codex turu yerine
yönetici düzeltmesi yapıldı. Çıktı: `ciktilar/gorev-010/son/` (tur 2'nin kopyası + iki düzeltme).

| Madde | Karar / yapılan |
| --- | --- |
| 2404 üçgen | `hand_geometry.py`: x0=5.8 halka olarak eklenmez, yalnız smoothstep başlangıcı (`for x in (7.5,9.2)`), `hand_start_ring` 3. Sonuç 2372 üçgen. |
| Normal harmanı (3 köşe bozuk) | Kaldırıldı; avuçta alan ağırlıklı ortalama. `palm_normals_dot_ge_0_2` true. |
| Avuç–parmak parlaklık ölçütü | **Bırakıldı.** Kötü tanımlanmış: avuç içi açısında parmak pikseli yok, diğer açılarda parmak maskesi gölge/parlama topluyor. Görsel değerlendirme esas. |
| Bilekte hafif daralma | Kabul edildi; oyun kamerasında (göz açısı) görünmüyor, gerçek bilekte de daralma var. Oyun testine bırakıldı. |

Doğrulama (`son/out`): `iqm_check` PASS, 2372 üçgen, 5 kemik; 1192 örnekte kesişim 0; sol bind farkı 0; animasyon/ZSK baytları
aynı; avuç 16 kenar, aralık 0.447, açı 29.9°.

Kurulum: `qzero/models/v_pistol.{iqm,zsk,png}`; önceki (gorev-003, tek elli) `qzero/models/yedek_x1f_oncesi/`.
Not: yeni model iki elli (gorev-006 soyundan); sol el/kol henüz iyileştirilmedi (sıradaki görev).
Sonraki adım: Emre oyunda bakar. Yeterli değilse yöntem değişir: tüplerden el yerine Blender'da gerçek el ağı
(alt bölümleme + bütçeye indirme).
