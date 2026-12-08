# Modèles d'altitude : géoïde des bases, relief des rovers (hub C)

Décisions du propriétaire : géoïde **RAF20 par défaut**, le plus de choix possible dans le
back-office ; relief : **le meilleur modèle libre**. **Propre au hub C** : le hub Rust n'a ni ces
réglages ni ces champs (il répond 404, la page affiche « Disponible avec le hub C »). Aucune ligne de
Rust, aucune migration (le réglage vit dans la table `settings`, clé `altimetrie`).

## Ce que fait le hub

1. **Altitude des bases au-dessus de la mer** (`GET /api/v1/bases-extras`) : à côté de
   `ellipsoidal_height_m` (hauteur au-dessus de l'ellipsoïde, tirée de la position de référence),
   `orthometric_height_m` = hauteur ellipsoïdale − ondulation du géoïde, au millimètre, avec
   `geoid_model` (le modèle employé, ou celui qui manque) et, quand il n'y a pas de chiffre sûr,
   `orthometric_reason`. Le document porte `geoid_enabled`. **Éteint par défaut.**
2. **Hauteur des rovers au-dessus du sol** (`agl_m` de `GET /api/v1/rovers/motion`, réglage
   « Hauteur des rovers au-dessus du sol », éteint par défaut, voir [srtm.md](srtm.md)) : le relief
   vient maintenant de plusieurs sources (IGN, Copernicus GLO-30 et GLO-90, SRTM), avec la correction
   du géoïde propre à chaque source. Champs ajoutés : `agl_source`, `agl_ground_datum` (système
   d'altitude du relief), `agl_ground_geoid_m` (ondulation lue, s'il en a fallu une), `agl_basis`
   (formule employée), `agl_note`, `agl_missing_grid` (grille de géoïde qui manque).

Rien de nouveau n'est collecté ni gardé : tout se calcule à la lecture.

**Jamais de chiffre inventé** : une grille absente, un point hors de la grille ou une valeur vide
donnent un champ nul et une raison, jamais une valeur approchée ni le modèle d'à côté sans le dire.

## Réglages (Système › Serveur › Conservation, carte « Modèles d'altitude »)

`GET /api/v1/altimetry/settings` (personnel : sans les chemins ; administrateur : avec) et
`PUT /api/v1/altimetry/settings` (**administrateur seulement**, champs à changer). Chaque changement
est écrit au journal de modération (action `altimetrie_reglage`, compte, valeurs avant et après) et
au journal du hub (sans le compte). Un champ inconnu ou faux est refusé (400) sans rien écrire.

| Champ | Défaut | Valeurs |
|---|---|---|
| `geoid_enabled` | `false` | altitude des bases au-dessus de la mer |
| `geoid_model` | `auto` | `auto`, `raf20`, `rac23`, `raf18b`, `ragtbt2016`, `ramart2016`, `rar07`, `ggguy15`, `ggm23v2`, `raspm2018`, `egm2008`, `egm96`, `custom` |
| `geoid_custom_file` | nul | grille de l'administrateur (`custom`) : nom de fichier `[A-Za-z0-9._-]`, `.tif`, `.tiff` ou `.gtx`, dans le dossier des géoïdes |
| `relief_source` | `auto` | `auto`, `ign`, `glo30`, `glo90`, `srtm` |
| `rover_geoid` | `relief` | géoïde supposé de l'altitude GGA quand la séparation du géoïde manque : `relief`, `egm96`, `egm2008`, `ellipsoide` |
| `dirs` | `geoide`, `ign`, `glo30`, `glo90`, `srtm` | dossiers **relatifs** au dossier racine (ni `..`, ni `/` au début, ni `//`) |

Le **dossier racine** se règle sur la machine, pas dans la page : variable `MH_ALTI_DIR` (chemin
absolu de moins de 240 caractères, sinon le hub refuse de démarrer). Sans elle, tout est nul avec la
raison `dossier_absent`. `MH_SRTM_DIR`, s'il est réglé, reste le dossier des tuiles SRTM (comme
avant) ; sinon c'est `MH_ALTI_DIR/srtm`. La page affiche, pour chaque modèle, si sa grille est là,
le nombre de dalles de chaque source, et les **crédits des modèles actifs**.

## Géoïdes

| Modèle | Fichier (PROJ-data) | Zone | Altitude obtenue | Licence |
|---|---|---|---|---|
| RAF20 | `fr_ign_RAF20.tif` | France continentale | NGF-IGN69 | Etalab 2.0 (IGN) |
| RAC23 | `fr_ign_RAC23.tif` | Corse | NGF-IGN78 | Etalab 2.0 (IGN) |
| RAF18b | `fr_ign_RAF18b.tif` | France continentale (ancienne grille) | NGF-IGN69 | Etalab 2.0 (IGN) |
| RAGTBT2016 | `fr_ign_RAGTBT2016.tif` | Guadeloupe | IGN 1988 | Etalab 2.0 (IGN) |
| RAMART2016 | `fr_ign_RAMART2016.tif` | Martinique | IGN 1987 | Etalab 2.0 (IGN) |
| RAR07 | `fr_ign_RAR07_bl.tif` | La Réunion | IGN 1989 | Etalab 2.0 (IGN) |
| GGGUY15 | `fr_ign_ggguy15.tif` | Guyane | NGG 1977 | Etalab 2.0 (IGN) |
| GGM23v2 | `fr_ign_ggm23v2.tif` | Mayotte | IGN 2023 Mayotte | Etalab 2.0 (IGN) |
| RASPM2018 | `fr_ign_RASPM2018.tif` | Saint-Pierre-et-Miquelon | Danger 1950 | Etalab 2.0 (IGN) |
| EGM2008 | `us_nga_egm08_25.tif` | monde (2,5′) | EGM2008 | domaine public (NGA) |
| EGM96 | `us_nga_egm96_15.tif` | monde (15′) | EGM96 | domaine public (NGA) |
| grille de l'administrateur | `geoid_custom_file` | sa grille | — | à sa charge |

**Mode automatique** : RAC23 en Corse, RAF20 en France continentale, la grille d'outre-mer là où
elle couvre, sinon EGM2008. Une grille française est écartée si les fonds de carte du hub disent que
le point est dans un autre pays (Genève, Bâle… sont dans l'emprise de RAF20) ; un point hors de la
grille ou sur une valeur vide passe au modèle suivant ; une grille **absente** arrête la recherche
avec la raison `grille_absente` et le modèle qui manque (on ne remplace pas en silence RAF20 par
EGM2008 : les deux diffèrent de 0,82 m à Paris). RAF18b et EGM96 ne sont jamais pris
automatiquement.

Raisons (`orthometric_reason`) : `eteint`, `position` (base sans position plausible),
`dossier_absent`, `grille_absente`, `grille_illisible`, `hors_grille`, `point_vide`.

## Relief

| Source | Dossier | Modèle | Altitude | Géoïde du relief | Licence |
|---|---|---|---|---|---|
| IGN RGE ALTI 5 m (ou 1 m), BD ALTI 25 m (ou 75 m) | `ign` (sous-dossiers parcourus, 4 niveaux) | MNT (sol nu) | NGF-IGN69 (NGF-IGN78 en Corse) | RAF20 (RAC23 en Corse) | Etalab 2.0 (IGN) |
| Copernicus GLO-30 | `glo30` | MNS (surface : arbres, toits) | EGM2008 | EGM2008 | Copernicus DEM (libre et gratuit, mention obligatoire) |
| Copernicus GLO-90 | `glo90` | MNS | EGM2008 | EGM2008 | idem |
| SRTM `.hgt` | `srtm` ou `MH_SRTM_DIR` | MNS (radar) | EGM96 | EGM96 | domaine public (USGS) |

**Automatique** : IGN là où une dalle couvre le point, sinon GLO-30, sinon GLO-90, sinon SRTM. Sans
aucune, la raison la plus parlante est rendue (`tuile_illisible` avant `valeur_hors_bornes`, avant
`point_vide`, avant `tuile_absente`).

- **IGN** : dalles ASCII Grid (`.asc`) en Lambert-93 (EPSG:2154, projection écrite ici d'après la
  formule publique de l'IGN, écart à `cs2cs` ≤ 1 µm). L'index des dalles est relu toutes les
  10 minutes ; une dalle illisible ou hors du quadrillage de son pas est écartée et comptée
  (`ign_tiles_ignored`). Les dalles d'un même pas forment une mosaïque : un point au bord d'une dalle
  prend ses voisins dans la dalle d'à côté. `xllcorner` (coin) et `xllcenter` (centre) sont lus
  tous les deux. Seule la France métropolitaine (Lambert-93) est prise : pas encore les DOM.
- **Copernicus** : dalles GeoTIFF COG de 1° × 1° nommées
  `Copernicus_DSM_COG_10_N45_00_E006_00_DEM.tif`, en « pixel-is-point » : le nœud nord-ouest est au
  degré entier, la ligne sud et la colonne est appartiennent aux dalles voisines. **Le pas en
  longitude change avec la latitude** (3600 colonnes sous 50°, 2400 de 50 à 60°, 1800 de 60 à 70°…) :
  l'interpolation lit chaque ligne de nœuds avec le pas de sa dalle, sans rééchantillonner. Une dalle
  absente du jeu (mer) donne `tuile_absente`, jamais 0.
- **SRTM** : comme avant ([srtm.md](srtm.md)).

## Hauteur des rovers au-dessus du sol

Soit H l'altitude du sol (dans le système du relief) et N_D l'ondulation du géoïde du relief.

- Si la GGA donne la séparation du géoïde (champ 11) non nulle : hauteur = (altitude GGA +
  séparation) − (H + N_D) (`agl_basis` = `hauteur_ellipsoidale`).
- Sinon (`agl_note` = `separation_absente` ou `separation_nulle`), selon `rover_geoid` :
  - `relief` (défaut, **comportement d'origine**) : hauteur = altitude GGA − H, les deux étant
    supposées au-dessus du même géoïde (`altitude_meme_geoide`) ;
  - `egm96`, `egm2008` : hauteur = altitude GGA + N_modèle − (H + N_D) (rien à corriger si c'est le
    géoïde du relief) (`geoide_recepteur_egm96`, `geoide_recepteur_egm2008`) ;
  - `ellipsoide` : hauteur = altitude GGA − (H + N_D) (`altitude_ellipsoidale`).

**Limite importante** : le caster ne transmet aujourd'hui que l'altitude de la GGA, **pas le
champ 11**. Le hub fait donc toujours comme si la séparation manquait (`agl_note` =
`separation_absente`), et l'écart de géoïde entre le récepteur et le relief reste possible (jusqu'à
environ 1 m en France entre EGM96, EGM2008 et NGF-IGN69). Transmettre le champ 11 demande une
modification du caster et une colonne de plus : **décision du propriétaire**.

Raisons (`agl_reason`) en plus de celles de [srtm.md](srtm.md) : `geoide_dossier_absent`,
`geoide_grille_absente`, `geoide_grille_illisible`, `geoide_hors_grille`, `geoide_point_vide`,
`geoide_position`, avec `agl_missing_grid` qui nomme la grille.

## Formats lus (`src/raster.c`)

- **GeoTIFF** classique (pas BigTIFF), premier IFD, une bande : entiers 8/16/32 bits signés ou non,
  réels 32/64 bits ; tuiles ou bandes ; sans compression, DEFLATE (8 et 32946), LZW (5) ;
  prédicteurs 1, 2 (entiers) et 3 (réels) ; petit- et gros-boutiste ; `ModelPixelScale` +
  `ModelTiepoint` ; `GTRasterTypeGeoKey` : « pixel-is-area » (le point d'attache est un coin) ou
  « pixel-is-point » (un centre) ; `GDAL_NODATA` ; `SCALE` et `OFFSET` de `GDAL_METADATA`. C'est la
  forme des grilles de PROJ-data et des dalles Copernicus.
- **GTX** (NOAA VDatum) : en-tête de 40 octets gros-boutiste, réels 32 bits, ligne 0 au sud, valeur
  vide −88,8888.
- **ASCII Grid** (ESRI, dalles IGN).
- **Pas pris** : `.tac` et `.mnt` de l'IGN (les grilles de l'IGN existent en GeoTIFF dans
  PROJ-data), BigTIFF, plusieurs bandes, JPEG.

Bornes : 2²⁰ lignes ou colonnes, morceaux de 32 Mio décompressés au plus, deux morceaux gardés par
grille, `.asc` de 128 Mio au plus ; pas de 1e-9 à 1e7, coin à moins de 1e8 (sinon la grille est
refusée). Une grille fait le tour de la Terre (EGM2008, EGM96) : la longitude est ramenée dans la
grille et la dernière colonne a pour voisine la première. L'interpolation est **bilinéaire** ; si
l'un des quatre nœuds voisins est vide, la valeur est refusée (`point_vide`), même s'il a un poids
nul.

## Installation des grilles (à la main, jamais par le hub)

`deploy/altimetrie/installer-grilles.py` (Python seul, sans dépendance ; 7z pour les archives IGN) :

```
python3 -I deploy/altimetrie/installer-grilles.py geoides --dossier /srv/alti/geoide           # RAF20, RAC23, DOM, EGM2008
python3 -I deploy/altimetrie/installer-grilles.py geoides --dossier /srv/alti/geoide --modeles tous
python3 -I deploy/altimetrie/installer-grilles.py glo30 --dossier /srv/alti/glo30 --zone 42 51 -5 9 --max 130
python3 -I deploy/altimetrie/installer-grilles.py ign --dossier /srv/alti/ign --url https://data.geopf.fr/…/RGEALTI_…_D075_….7z --md5 …
```

- géoïdes : PROJ-data **1.25.0** (raw.githubusercontent.com, ou `--source cdn` pour cdn.proj.org),
  taille et SHA-256 de chaque grille vérifiées (une grille changée est refusée) ;
- Copernicus : jeu public d'AWS Open Data, ETag (MD5) et dimensions vérifiés ; dalles hors de la
  liste du jeu (mer) sautées ; environ 25 à 45 Mo par dalle GLO-30 (France métropolitaine :
  environ 120 dalles, 4 Go) ;
- IGN : archive `.7z` d'un département (adresse prise sur la Géoplateforme), empreinte MD5 ou
  SHA-256 si on la donne, chemins de l'archive contrôlés (ni absolus ni `..`), en-têtes vérifiés
  (Lambert-93, pas de 1, 5, 25 ou 75 m) ; ou `--depuis` un dossier déjà décompressé.

Écriture atomique, fichier `SOURCES.txt` (origine, licence, crédit) dans chaque dossier.

## Essais et mesures

| Essai | Résultat (13/12/2026) |
|---|---|
| `tests/test_altimetrie.c` (`make alti-check`, ASan/UBSan ; `make alti-valgrind`) | 513 vérifications ; extraits réels de RAF20, EGM2008, EGM96 (GeoTIFF et GTX) comparés à `cct` sur les grilles entières : écart ≤ 2 µm ; Lambert-93 contre `cs2cs` ; 10 sortes de GeoTIFF synthétiques, GTX mondial, ASCII Grid ; mosaïques Copernicus de part et d'autre de 50° N et IGN 5 m / 25 m ; choix automatique sur 13 lieux ; fichiers tronqués et abîmés |
| même essai avec `ALTI_VRAIES=<dossier des grilles entières>` | emprises de la table confrontées aux 9 grilles réelles du mode automatique : identiques |
| `tools/compare_alti_proj.py` (local, PROJ 9.9) | 11 grilles entières × 2 000 points tirés au hasard (+ 6 sur la couture de 180° pour EGM) : écart maximal 1e-9 m. Seul désaccord : RAR07 (La Réunion), 89 points sur 2 000 près des côtes où un des quatre nœuds est vide : PROJ rend une moyenne des nœuds restants, le hub refuse (`point_vide`) ; tous les autres points refusés le sont des deux côtés. Lambert-93 : 2 000 points, écart ≤ 1 µm |
| vraies dalles Copernicus GLO-30 (N45 E006, N50 E002) | nœuds décodés identiques au décodeur Python indépendant (5 fenêtres de 10 × 10 par dalle) ; mont Blanc 4 800,8 m (MNS) ; GLO-90 N50 E002 lue (800 × 1 200) |
| `fuzz_raster`, `fuzz_altimetrie` (libFuzzer, ASan/UBSan) | 7,6 et 20,7 millions d'exécutions sans plantage (un cas trouvé et corrigé : pas de pixel absurde, désormais refusé) |
| `tools/essai_altimetrie.py` (`make essai-altimetrie`, hub sur base jetable) | 55 vérifications : défauts, droits, refus, journal, valeurs de Paris (RAF20, EGM2008, grille de l'administrateur), raisons, relief IGN / GLO-30 / absent, géoïde du récepteur, crédits, sans `MH_ALTI_DIR` |
| `tools/essai_rovers_agl.py` | inchangé, toujours vert (comportement d'origine gardé par défaut) |
| `deploy/altimetrie/test_installer_grilles.py` | serveur local, fichiers synthétiques : empreintes justes et fausses, mer, archives `.7z` |
| `scripts/test-hub-altimetrie-ui.cjs` | carte du back-office : formulaire de l'administrateur, état seul pour les autres, corps envoyé, crédits échappés, repli 404 |
| banc de parité avec le hub Rust (`make banc`, 128 scénarios) | 4 245 réponses sur 4 245 identiques : aucune route commune ne change. 34 écarts hors des réponses (en-tête `MIME-Version` des courriels, dialogue SMTP, alerte `hub:qc_stalled`) : les mêmes, à l'identique, avec le hub C de `travail/lot-donnees-1` sans ce chantier |
| installation réelle | géoïdes (11 grilles depuis GitHub, empreintes justes), GLO-30 N45 E006, GLO-90 N50 E002, dalle en mer sautée : faits le 13/12/2026 |

**Pas vérifié** : téléchargement IGN réel (Géoplateforme et cdn.proj.org injoignables depuis
l'environnement de travail ; le chemin IGN est essayé seulement sur des archives synthétiques) ;
texte exact de la licence Copernicus (site de l'ESA injoignable : la mention reprise est celle
qu'exige le produit, à relire) ; aucun essai sur une vraie Station ou un vrai rover.

Précision (ordres de grandeur annoncés par les producteurs, non mesurés ici) : RAF20 quelques
centimètres ; EGM2008 environ 10 à 20 cm ; relief IGN RGE ALTI de quelques décimètres (lidar) à
quelques mètres ; Copernicus GLO-30 quelques mètres, mais **MNS** (sommet des arbres et des toits) ;
SRTM une dizaine de mètres.

## Fichiers

`src/raster.c`, `src/geoide.c`, `src/relief.c`, `src/altimetrie.c` (partie pure), `src/alti_hub.c`
(caches et liaison avec le hub), `src/routes_altimetrie.c`, `src/routes_bases_extras.c`,
`src/routes_rovers_mouvement.c`, `mk/altimetrie.mk`, `tools/alti_grilles.py`,
`tools/compare_alti_proj.py`, `tools/essai_altimetrie.py`, `deploy/altimetrie/`,
`tests/donnees/altimetrie/` (extraits, `LISEZMOI.md`).
