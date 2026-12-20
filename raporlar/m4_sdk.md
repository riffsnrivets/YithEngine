# M4: projeyi görmemiş ajanla SDK sınaması (20 Aralık 2026)

**Sonuç: geçti, bir kayıtla.** Codex iki belgeyle `deneme` oyununu açtı, cephane kutusu ve yeni düşman ekledi, oyun motorda çalıştı.
Kapı Codex'in kendi koşusunda kırmızıydı (korumalı alanın izinleri); aynı klasörde korumalı alan dışında yeşil (263 sn).

| Soru | Yanıt |
|---|---|
| Motor koduna dokundu mu? | Hayır. Depoda hiçbir dosya değişmedi; her şey `deneme` klasöründe. |
| Kapı kaç kez koştu? | Codex 1 kez: kırmızı. Ben 1 kez, korumalı alan dışında: yeşil. |
| Oyun testi | Codex kendi testini yazdı; 3. koşuda geçti. Ben yeniden koştum: geçti. |
| Yasak dosyalar | Komutlarında ve çıktılarında git geçmişi, `DURUM.md` ya da kart içeriği yok. |

## Ne yaptı

- Cephane: `ammo_pistol_bonus`, 24 mermi, `oda1` başlangıcında. Düşman: `robot_hizli.lua`, robot modeliyle 60 canlı, daha hızlı.
- İkisi de çıkış kilidine, kayda ve yüklemeye bağlı. Testi bunları motorda denedi: kutu temasla 24 mermi veriyor, robotun 47 canı
  kayıttan ve `z_lua_reload`dan sonra duruyor, robot yaşarken çıkış kilitli, ölünce `oda2` açılıyor.

## Nerede takıldı

- **Kapı:** MSYS2 `bash` korumalı alanda başlayamadı (`couldn't create signal pipe, Win32 error 5`), Python testleri kendi geçici klasörlerine
  erişemedi (`WinError 5`). Codex bunu doğru teşhis etti ve kapıyı değiştirmeye kalkmadı.
- **Oyun testi:** ilk iki koşu kendi betiğindeki hatalardandı (bekleme eksikti; yüklemede yanlış oyuncu seçildi).
- Codex'in ilk oturumu bilgisayarın belleği azaldığı için kesildi; aynı oturum yol gösterilmeden sürdürüldü.

## Kılavuzda bulamayıp başka yerde aradıkları

| Aranan | Bulduğu yer | Kılavuzda şimdi |
|---|---|---|
| Lua ile konan düşmanda modelin hazırlanması | `robot.lua` | 5. adım, "Harita çizmeden dene" |
| Örnek haritalarda boş yer, koordinat | `tools/maps/oda/gen_oda.py` | 5. adım |
| Oyunu elle oynamadan deneme, `ingame` sonrası bekleme | `tools/oyun/` | 7. adım |
| Kapının neyi sınadığı, ne istediği | `tools/kapi.py` | 7. adım |

`campaign.lua`, `pickups.lua`, `weapons.lua` ve `yeni_oyun.py` dosyalarını da okudu; kılavuz bunlara zaten yönlendiriyor.
Eklenen Lua ve `z_script` parçaları yeni açılmış bir oyunda harfiyen uygulandı ve motorda çalıştı; model uyarısı robotsuz bir haritada
(`lq_e0m1`) satır silinerek ve silinmeden denendi.

## Sınırlar

- Codex'in sayıları ve adları kılavuzdaki örnekle aynı. Bu, kılavuzun izlenebildiğini gösterir; kılavuzda olmayan bir şeyi
  yalnız `LUA_API.md` ile yapabildiğini göstermez.
- 6. adım (TrenchBroom'da oda çizme) denenmedi: düşman Lua ile kondu.
- Dal `kart/m4-codex` boş (commit yok), birleştirilecek bir şey de yok. Oyun ve test günlükleri: `C:\Quake Zero\m4_codex`.
