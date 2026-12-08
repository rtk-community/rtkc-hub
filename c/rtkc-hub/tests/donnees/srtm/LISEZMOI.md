# Extrait d'une vraie tuile SRTM (essais de `src/srtm.c`)

`N31W008_toubkal_r3368_c290_32x32.bin` : 32 × 32 points (2 048 octets, entiers signés 16 bits
gros-boutistes, ligne par ligne du nord au sud) découpés dans une vraie tuile, lignes 3368 à 3399 et
colonnes 290 à 321 (massif du Toubkal, Haut Atlas, Maroc ; latitudes 31,0558 à 31,0644 N,
longitudes 7,9194 à 7,9108 W). Ce n'est **pas** une tuile complète : les essais la replacent dans
une tuile creuse de taille réelle.

| | |
|---|---|
| Tuile d'origine | `N31W008.hgt.gz`, jeu public **Terrain Tiles** (AWS Open Data, Mapzen), format « skadi » : <https://elevation-tiles-prod.s3.amazonaws.com/skadi/N31/N31W008.hgt.gz> (`Last-Modified` 26/04/2016) |
| Empreintes | ETag S3 `ee5e88c286a04f329953f038ac6dd9f1-2` (vérifié) ; SHA-256 du `.gz` `fe6ec471802f01a4126d460f1d5af5b6c29c60ff09ba45469c688136d516b1ed` ; SHA-256 de l'extrait `3657cf689fae1acc949eb79eae2d2a59c086dbc5fe8ae5d667b1b60f98dda959` |
| Source des altitudes à cet endroit | **SRTM** seule (base des emprises `footprints.geojson.gz` du jeu, consultée le 13/12/2026 : `srtm/N31W008.tif`, plus GMTED et ETOPO1 aux zooms grossiers) |
| Licence | SRTM : domaine public (NASA/NGA, distribuée par l'USGS ; « SRTM data courtesy of the U.S. Geological Survey ») |
| Référentiel | mètres au-dessus du géoïde EGM96 |

`oracle.py` refait l'extrait et calcule les altitudes attendues par `tests/test_srtm.c` depuis la
tuile **entière** (et non depuis l'extrait), avec numpy. Pour le relancer : télécharger la tuile
(`python3 -I deploy/srtm/installer-tuiles.py --dossier /chemin/absolu --zone 31 31.5 -8 -7.5`),
puis `python3 -I oracle.py /chemin/absolu/N31W008.hgt`.

Les autres tuiles des essais (plan incliné, point vide, fond de mer, mauvaise taille…) sont
**synthétiques** et nommées comme telles dans `tests/test_srtm.c` et `tools/essai_rovers_agl.py`.
