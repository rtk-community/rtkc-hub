# Extraits de vraies grilles de géoïde (essais de `src/raster.c` et `src/geoide.c`)

Petits morceaux autour de Paris, découpés dans les grilles **entières** de PROJ-data (version
1.25.0, <https://github.com/OSGeo/PROJ-data>), chacun en GeoTIFF (même disposition que les grilles
de PROJ, mais d'une autre sorte de compression pour essayer chaque décodeur) et en GTX. Ce ne sont
**pas** des grilles complètes : un point hors de l'extrait donne « hors_grille ».

| Fichier | Grille d'origine (SHA-256) | Nœuds gardés | Forme du GeoTIFF |
|---|---|---|---|
| `fr_ign_RAF20_paris.tif`, `.gtx` | `fr_ign/fr_ign_RAF20.tif` (`dc0cc2a3…f25605`) | lignes 100 à 117, colonnes 225 à 244 : longitudes 2,0 à 2,633°, latitudes 48,575 à 49,0° | tuiles 16 × 16, DEFLATE, prédicteur 3, petit-boutiste |
| `us_nga_egm08_25_paris.tif`, `.gtx` | `us_nga/us_nga_egm08_25.tif` (`4191d471…bef17a`) | lignes 982 à 993, colonnes 4370 à 4383 : longitudes 2,083 à 2,625°, latitudes 48,625 à 49,083° | bandes de 5 lignes, LZW, sans prédicteur |
| `us_nga_egm96_15_paris.tif`, `.gtx` | `us_nga/us_nga_egm96_15.tif` (`db493027…e0b78d`) | lignes 162 à 167, colonnes 726 à 733 : longitudes 1,5 à 3,25°, latitudes 48,25 à 49,5° | bandes de 6 lignes, sans compression, gros-boutiste |

Empreintes SHA-256 des extraits :

```
52559238a44ac1d13aadbda656e05534a0fcc5e952e97c0a9d35b9415211fc0a  fr_ign_RAF20_paris.tif
c74c59555da538adc7350c22afc43ed642450f267cebcff964a74c61d52fb1e1  fr_ign_RAF20_paris.gtx
1ffe9049304b76ec47fb6c4582aa4cd95ee9de33e20de1a6703ac51b50ca7511  us_nga_egm08_25_paris.tif
d2823910981acf210cca01237eb99c54dd78a75b58707b87a448743ab8049356  us_nga_egm08_25_paris.gtx
66d6d8f92e14414c9db4043f423b1963c9c8a3f96983f46757407d2288a8668e  us_nga_egm96_15_paris.tif
a05414f43e57075f16cba2305d9b90c2de610a80fd3af37e5c7f5b9a99527481  us_nga_egm96_15_paris.gtx
```

Pour les refaire (résultat identique, octet pour octet) :

```
python3 -I deploy/altimetrie/installer-grilles.py geoides --dossier /chemin/absolu --modeles raf20,egm2008,egm96
python3 -I tools/alti_grilles.py extraits /chemin/absolu tests/donnees/altimetrie
```

**Valeurs attendues** (`tests/test_altimetrie.c`) : calculées par PROJ 9.9 sur les grilles
**entières**, et non sur les extraits, par exemple :

```
echo "2.3522 48.8566 0" | cct -d 9 +proj=vgridshift +grids=/chemin/absolu/fr_ign_RAF20.tif +multiplier=1
```

**Licences.** RAF20 : IGN, Licence Ouverte Etalab 2.0 (crédit : « IGN – grille RAF20 », conversion
PROJ-data). EGM2008 et EGM96 : NGA (États-Unis), domaine public. Inscrits à `THIRD_PARTY.md`.

Les autres grilles des essais (toutes les sortes de GeoTIFF, GTX mondial, ASCII Grid, dalles au nom
des Copernicus GLO-30, dalles IGN en Lambert-93) sont **synthétiques**, fabriquées à chaque essai par
`tools/alti_grilles.py synthetiques` : rien de binaire de plus dans le dépôt.
