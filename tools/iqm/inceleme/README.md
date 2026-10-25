# IQM görsel inceleme (motorun gördüğü gibi)

Önizlemeleri Blender kaynak sahnesinden değil, motorun okuduğu IQM'den üretmek için.

1. `py -3 iqm2obj.py model.iqm out.obj <sekans> <kare>` — kareyi motor gibi pozlar (kemik pozu → global
   matris → bind tersine göre skin, vertex başına 4 ağırlık), OBJ yazar. IQM üçgenleri saat yönünde
   (motorun ön yüzü); OBJ'ye ters sırayla yazılır.
2. `blender -b --factory-startup --python render_culled.py -- out.obj doku.png onek [kaynak.blend]` —
   Workbench, **arka yüzler atılarak** (motordaki gibi) gözden (90° FOV), göz yakın, yan, üst, arka
   görünüşler; kaynak .blend verilirse aynı kameralarla onu da çizer (karşılaştırma).
