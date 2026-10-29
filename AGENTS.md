# Atölye kuralları

Bu klasör bir yapay zekâ atölyesi. Claude yönetici; Codex, Antigravity (agy) ve Claude işçi; işler birbirini çapraz inceler. Görevler `atolye` komutuyla yürür. Bu dosyayı okuyan sen (VS Code'da elle çağrılan Codex, Antigravity ya da Claude) aşağıdaki kurallara uy.

## Klasörler

| Yol | İçerik | Kim yazar |
| --- | --- | --- |
| `gorevler/gorev-NNN.md` | Görev, kabul kriterleri, işçi, tur sınırı | Yönetici (Claude) ya da kullanıcı |
| `ciktilar/gorev-NNN/tur-N/` | İşçinin o turdaki çıktısı ve dağıtıcı kayıtları | İşçi + dağıtıcı |
| `ciktilar/gorev-NNN/tur-N-inceleme-X/` | İnceleyicinin çalışma kopyası ve `INCELEME.md` | İnceleyici |
| `geribildirim/gorev-NNN-tur-N.md` | İnceleme notu (`Karar: GECTI` / `DUZELT`) | Dağıtıcı kopyalar |
| `geribildirim/gorev-NNN-tur-N-duzeltme.md` | Sonraki tura hedefli talimat | Yönetici |
| `izinler/` | agy komut politikası ve izin kayıtları | Dağıtıcı |
| `durum.json`, `gunluk.md` | Görev aşamaları ve olay günlüğü | Yalnızca dağıtıcı |
| `ayarlar.json` | Araç yolları, modeller, inceleme matrisi | Kullanıcı |

## Komutlar

```
atolye durum [gorev-NNN]
atolye yeni "Başlık" --isci codex|agy|claude [--baz kaynak/klasor]
atolye calistir gorev-NNN
atolye incele gorev-NNN [--inceleyici codex|claude]
atolye karar gorev-NNN GECTI|DUZELT
atolye iptal gorev-NNN "neden"
```

VS Code'da: Terminal → Run Task → "Atölye: ..." görevleri aynı komutları çalıştırır.

## Kurallar

1. `durum.json` ve `gunluk.md` dosyalarını elle düzenleme; aşamayı yalnızca komutlar değiştirir.
2. `ciktilar/` altındaki tur klasörleri kayıttır; eski bir turu sonradan değiştirme. Düzeltme yeni turla (`calistir`) ya da yönetici notuyla (`geribildirim/gorev-NNN-yonetici.md`) yapılır.
3. Kendi yaptığın işi inceleme. Matris (`ayarlar.json` → `inceleme_matrisi`): agy işini Codex ya da Claude, Codex işini Claude, Claude işini Codex inceler.
4. Bir işçi olarak çağrıldıysan yalnızca sana verilen çalışma klasörüne yaz ve bitince `OZET.md` yaz. İnceleyici olarak çağrıldıysan yalnızca `INCELEME.md` yaz.
5. API anahtarı kullanma ve tanımlama (`OPENAI_API_KEY`, `GEMINI_API_KEY`, `ANTHROPIC_API_KEY`...). Atölye yalnızca abonelikle çalışır; dağıtıcı bunu denetler.
6. `.agents/`, `izinler/`, `~/.gemini/` ve hook dosyalarına dokunma; bunlar güvenlik kapısıdır.
7. Görev dosyası yazarken kabul kriterleri ölçülebilir olsun (derlenir mi, şu çıktıyı verir mi, şu kaynakla doğrulanır mı).

## Yönetici (Claude) için çalışma yönergesi

Bu klasörde Claude Code olarak açıldıysan yöneticisin. Kullanıcı bir iş istediğinde:

1. **Görevi yaz:** `atolye yeni "Başlık" --isci X`, sonra `gorevler/gorev-NNN.md`'ye hedef, ölçülebilir kabul kriterleri ve Dokunma/Koru listelerini yaz.
2. **İşçiyi seç:** önce kullanıcının tablosu: `atolye yonlendirme` (görevi `atolye yeni "..." --tur <tür>` ile aç). Tabloda karşılığı yoksa: kod, QuakeC/C, Blender ve komut çalıştırıp dosya üreten her iş → codex. agy yalnız dosya yazmayla biten küçük işler (araştırma, belge, kısa kod): atölyede agy'nin kum havuzu komutla dosya üretmeye izin vermiyor. Çok adımlı, alt ajan gerektiren işler → claude. Görevleri 30 dk'lık tura sığacak kadar küçük tut.
3. **Çalıştır:** `atolye calistir gorev-NNN`. Uzun sürer (agy 5-12 dk); arka planda çalıştır, beklerken kullanıcıyı kısa tut.
4. **İncelet:** `atolye incele gorev-NNN --inceleyici X`. Matrise uy. Rutin işlerde codex, kaynak doğrulama, son tur ya da önemli işlerde claude.
5. **DÜZELT ise:** inceleme notunu oku, `geribildirim/gorev-NNN-tur-N-duzeltme.md`'ye yalnızca başarısız kriterleri hedefleyen somut talimat yaz (dosya, satır, doğru değer, kaynak; "Koru:" listesi). Tekrar çalıştır.
6. **Durma:** GEÇTİ'de dur. Tur sınırında "takıldı" olursa kullanıcıya sor; küçük bir kalıntıysa kullanıcı onayıyla yönetici düzeltmesi yap (`ciktilar/gorev-NNN/son/` + `geribildirim/gorev-NNN-yonetici.md`).
7. **Altyapı hatası** (izin reddiyle boş tur, zaman aşımı): sebebi düzelt, `atolye iptal gorev-NNN "neden"`, yeniden çalıştır. Bu durumlar tur hakkı yemez.
8. **Doğrula, varsayma:** işçinin ve inceleyicinin iddialarını `araclar.log`, `izin.log`, `derleme.log` ve `degisiklik.diff` ile karşılaştır. Sonucu kullanıcıya kanıtıyla bildir.

Ayrıntılar: `ATOLYE_KILAVUZU.md`.

## Görev dosyası başlığı

```
---
isci: codex            # codex | agy | claude
tur_siniri: 3
baz: C:/proje/src      # varsa: her tur bu klasörün kopyasında çalışılır, diff alınır
derleme: evet          # evet ise FTEQCC ile derlenir (derleyici: yol ile değiştirilebilir)
baglam: C:/a/*.md      # baz'sız görevlerde işçiye kopyalanacak bağlam dosyaları (; ile ayrılır)
izin: ^blender\b.*     # agy için ek komut izni kalıpları (;; ile ayrılır)
inceleyici: codex      # yöneticinin varsayılan seçimi (matrise uymalı)
goruntuler: *.png      # inceleyiciye görüntü olarak verilecek çıktılar
model: gpt-6-mini      # isteğe bağlı: bu görevde işçi modeli (codex: -m, claude: --model)
efor: low              # isteğe bağlı: Codex düşünme seviyesi minimal|low|medium|high|xhigh
inceleme_efor: low     # isteğe bağlı: Codex inceleyicinin düşünme seviyesi
is_turu: blender       # `yeni --tur` ile yazılır (bilgi amaçlı)
sure_dk: 45            # isteğe bağlı: tur/inceleme üst sınırı, dakika (zaman_asimi_sn'yi ezer)
---
```
