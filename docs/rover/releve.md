# Relevé de terrain dans Rover de RTK Community — plan

Demande du propriétaire (5/11, 14 h 14 à 14 h 18) : une application de relevé **libre**, façon
SW Maps, « qui corrige plein de trucs », **dans Rover de RTK Community** (pas QField, « une usine à
gaz »). Premier lot : carte avec fonds IGN et OSM, couches avec attributs, Lambert-93 et
altitudes NGF, implantation de points. Ce que SW Maps fait et ne fait pas :
[`audit-sw-maps.md`](audit-sw-maps.md). un agent commence ; **Fable relit et poursuit le 11/11**.

## Principes

1. **Le calcul en Rust, l'écran en Kotlin.** Tout ce qui se calcule (projections, géoïde,
   implantation, couches, exports, contrôle de qualité) est dans le crate `espace-rover/releve`,
   essayé sur l'ordinateur et comparé à des références indépendantes (PROJ). L'application
   l'appelle par le pont JNI : `Core.nativeReleve(json)`, une opération `{"op": …}`, une réponse
   `{"ok": …}` (`espace-rover/releve/src/api.rs`). L'écran ne fait aucun calcul géodésique.
2. **Le repère est dit.** Une position RTK est dans le repère de la base. Les bases Centipède et
   RTK Community sont en RGF93 v2b (ETRF2000) : Lambert, CC et altitudes NGF s'appliquent
   directement. Chaque point enregistre le repère, la base (point de montage, identifiant
   RTCM, coordonnée 1005) et l'âge des corrections. Base dans un autre repère (ITRF2020) :
   avertissement, puis transformation (lot R5, `gnss-engine/src/frames.rs` sait déjà faire
   ITRF2020 → ETRF2000).
3. **Hors ligne d'abord.** Grilles de l'IGN embarquées (RAF20, RAC23 : 650 ko), tuiles mises en
   cache, couches dans un fichier GeoPackage du téléphone, rien n'exige le réseau sauf les fonds
   non encore vus et le NTRIP.
4. **Rien d'automatique sur la qualité sans le dire** : un point refusé l'est avec sa raison
   (flottant, âge des corrections, dispersion, alerte du hub sur la base).

## Lots

| Lot | Contenu | État |
| --- | --- | --- |
| R1 | `releve` : Lambert-93, CC42–CC50 (conformes à PROJ 9.8.1 à 0,1 mm), RAF20 et RAC23 (identiques à PROJ `vgridshift`), implantation point et ligne, API JSON ; bloc `fr` dans la position du rover (Lambert-93, CC conseillée, altitude NGF avec grille et système) ; pont JNI `nativeReleve` | **fait le 5/11** |
| R2 | Couches : modèle (points, lignes, surfaces ; champs texte, nombre, entier, liste, case, date, photo), stockage GeoPackage (lisible par QGIS, vérifié avec GDAL 3.12), point moyenné avec règles dites (`moyenne.rs`), qualité et base de chaque objet, longueurs et surfaces, exports GeoJSON et CSV (Lambert + NGF) ; API `moyenne`, `projet_ouvrir`, `couches`, `couche_creer`, `objet_ajouter`, `objets`, `objet_supprimer`, `exporter` | **fait le 5/11** |
| R3 | Écran `ReleveActivity` (bouton « Relevé et carte » de l'écran principal) : carte `TileMap` (Géoplateforme : plan IGN, photographies aériennes, cadastre ; OSM ; cache disque), position, précision et qualité en couleur, Lambert-93 et altitude NGF en tête, objets des couches ; implantation (saisie E/N, point d'une couche, appui long sur la carte) : distance, gisement, écarts nord/est, déblai ou remblai | **compilé et testé sur JVM** (texte d'implantation), **pas encore sur le terrain** |
| R4 | Couches (création avec champs), formulaire d'attributs, mesure d'un point avec aperçu des règles chaque seconde, refus expliqué et « enregistrer quand même », lignes et surfaces sommet par sommet, exports GeoJSON, CSV et GeoPackage, réglage des règles et de la hauteur d'instrument | **compilé et testé sur JVM** (règles, nom de couche, exports), **pas encore sur le terrain** |
| R5 | Repère de la base fourni par le hub (contrat R3 : `reference_frame` dans l'API du rover ; la colonne en base s'appelle `ref_frame`), transformation ITRF2020 → RGF93 v2b ; centre de phase de l'antenne du rover (ARP + PCO) ; contrôle sur point connu ; rapport de qualité par point | **calcul testé** (PROJ 9.8.1 à 0,1 mm, ANTEX, point connu), **pas branché à l'écran, pas encore sur le terrain** |
| R6 | Photos, import de points à implanter (CSV en Lambert ou CC), KML, DXF ; calculs (gisement et distance, intersection). Pas de Shapefile : la caisse Rust `shapefile` est sous licence MIT, compatible, mais elle n'est pas ajoutée (le verrouillage Cargo ne se régénère pas ici) | **calcul et exports testés** (CSV, KML, DXF, photo dans le GeoPackage), **pas branché à l'écran, pas encore sur le terrain** |

## Fonds de carte

Tuiles WMTS de la Géoplateforme de l'IGN, sans clé, pyramide `PM` (Web Mercator) :
`https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&TILEMATRIXSET=PM&TILEMATRIX={z}&TILECOL={x}&TILEROW={y}&LAYER=…&STYLE=…&FORMAT=…`

| Fond | `LAYER` | `STYLE` | `FORMAT` |
| --- | --- | --- | --- |
| Plan IGN | `GEOGRAPHICALGRIDSYSTEMS.PLANIGNV2` | `normal` | `image/png` |
| Photographies aériennes | `ORTHOIMAGERY.ORTHOPHOTOS` | `normal` | `image/jpeg` |
| Cadastre (surimpression) | `CADASTRALPARCELS.PARCELLAIRE_EXPRESS` | `PCI vecteur` (à confirmer sur les capacités du service) | `image/png` |

OpenStreetMap : `https://tile.openstreetmap.org/{z}/{x}/{y}.png`, avec l'en-tête `User-Agent`
de l'application et le cache exigés par la politique d'usage d'OSM (pas de téléchargement en
masse). Attribution affichée sur la carte : « © IGN Géoplateforme », « © contributeurs
OpenStreetMap ».

## Vérification

- Rust : `cargo test --manifest-path espace-rover/Cargo.toml -p releve -p rover-core -p rover-android` (références PROJ dans les essais).
- Kotlin : pas de SDK Android dans la session. Contrôle de syntaxe (tree-sitter,
  `/home/user/ktcheck/check.py`) ; la compilation réelle se fait en CI (flux Android, une fois
  par jour avec l'envoi groupé). Le compilateur Kotlin officiel (JetBrains) avec un `android.jar`
  permettrait de vérifier les types sur place : son exécution a été refusée par le garde-fou de
  la session le 5/11 ; à autoriser par le propriétaire si utile.
- Essai sur le terrain par le propriétaire (OnePlus 12, SmartAnt) après chaque APK.

## Dans le navigateur

La page statique du hub (`/rover`, fichier `rover.html`) calcule, dans la section Calculs :
le gisement de deux points saisis (pas la position du récepteur), l'intersection de deux droites,
et la lecture d'un CSV déjà projeté (colonnes `nom`, `e`, `n`, `alt`). Les points relevés
s'exportent en KML et en DXF. Le fichier s'appelle `plan-local-….dxf` : mètres autour du premier
point, à partir de la latitude et de la longitude, pas le Lambert-93 de l'application Android.
Les photos jointes se téléchargent en JSON. Aucun fond de carte nouveau : les tuiles déjà prévues
(Géoplateforme, OpenStreetMap) ne sont pas chargées par cet écran de calcul.

Les fonctions pures sont essayées par `node scripts/rover-pwa-check.mjs`. Cette relecture n'a pas
refait un parcours du navigateur sur la route `/rover` du hub. À essayer sur le terrain : un relevé
réel exporté en KML, et le DXF de plan local ouvert dans un dessin.

## Questions ouvertes

- Repère des bases : toutes en RGF93 v2b sur Centipède ? Le hub transmet `reference_frame`
  (contrat R3). L'époque des coordonnées de la base, elle, n'est pas dans ce contrat (PR 19).
- Antenne du rover (SmartAnt, ANN-MB-00…) : modèle et PCO à proposer dans une liste (R5).
- Nom du module dans l'application : « Relevé » ?
