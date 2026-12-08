# Ce qui manque à SW Maps — audit du 5 novembre 2026

Pourquoi : SW Maps est l'application de relevé que la communauté Centipède utilise le plus sur
Android. Le propriétaire a demandé (5/11, 14 h 14) une application **libre, du même genre, qui
corrige ce qui ne va pas**, construite dans Rover de RTK Community. Cet audit dit ce que SW Maps fait bien
(à égaler), ce qui lui manque (à faire mieux) et ce qu'on en retient pour le module de relevé
(`docs/rover/releve.md`).

Sources : fiche Google Play (mise à jour du 8/9/2026, 1 M+ téléchargements, 4,2 étoiles), journal
des versions Android de l'éditeur (Aviyaan Tech, version 3.0.0 du 16/12/2024), manuel 3.0,
documentation de GNSS Master (application sœur), forum GéoCommuns (section RTK – Centipède), essai
du propriétaire le 5/11 (OnePlus 12, Android 16, ArduSimple SmartAnt). SW Maps n'a pas été
installé ni essayé dans la session : ce qui suit vient de ces sources.

## 1. Ce que SW Maps fait bien (le niveau à atteindre)

- Récepteurs externes en Bluetooth classique, Bluetooth LE (sans appairage depuis la 3.0), USB ;
  client NTRIP v1 et v2 intégré, plusieurs casters enregistrés ; corrections aussi par TCP direct
  (version de septembre 2026).
- Couches de points, lignes et surfaces avec attributs : texte, nombre, liste, cases à cocher,
  photo, son, vidéo ; gabarits réutilisables ; étiquettes ; traces.
- Fonds en ligne (OSM, Google) et couches WMTS, TMS, XYZ, WMS **mises en cache hors ligne** ;
  MBTiles, KML, Shapefile, GeoPackage, PDF géoréférencés en surimpression.
- Exports KMZ (photos incluses), Shapefile, GeoJSON, GeoPackage, XLSX/ODS, CSV, GPX.
- Depuis la 3.0 : système de coordonnées projeté par projet (code EPSG), saisie de points en
  coordonnées projetées, implantation de points et de lignes (avec décalages), géoïde en fichier
  GTX, moyenne qui repart quand le récepteur bouge.
- Depuis septembre 2026 : précision minimale et âge maximal des corrections pour enregistrer un
  point ; heure de début et nombre d'époques moyennées dans les exports.
- Gratuit, sans publicité, Android et iOS.

## 2. Ce qui lui manque

### 2.1 Il est fermé, et on en dépend

- **Logiciel propriétaire** d'un seul éditeur. Personne ne peut vérifier ses calculs (projection,
  géoïde, moyenne), ni corriger une régression.
- Régressions vécues par la communauté :
  - après la mise à jour 3.0 (fin 2024), un rover Centipède V5.1 (Drotek) reste en « Fix Type
    Invalid » ;
  - la position fictive transmise aux autres applications est cassée jusqu'à la 3.0.10.1. Une case
    « Enable mock location output » a dû être ajoutée.
  
  Seul recours : attendre l'éditeur, ou passer par GNSS Master.
- **Il ne partage pas le récepteur.** Il ne lit le NMEA qu'en Bluetooth ou USB : pas de NMEA en TCP
  depuis une autre application. Le seul lien d'application à application (« External App ») est
  privé et réservé à GNSS Master. C'est la cause de l'échec de l'essai du 5/11 avec Rover de RTK Community.
  Il faut choisir : SW Maps tient le récepteur, ou il se contente de la position fictive (sans
  l'état fixe ou flottant).

### 2.2 Géodésie française : possible, mais à la main et sans garde-fou

- **Altitudes NGF** : il faut trouver soi-même la grille RAF20 au format GTX, la copier dans
  `SW_Maps/Geoids`, puis la choisir. Centibreizh et le forum en diffusent des copies. Sans elle,
  SW Maps enregistre la hauteur au-dessus du géoïde **du récepteur** (EGM96 sur un F9P), à des
  décimètres de l'altitude NGF-IGN69. Rien ne prévient.
- **Lambert-93 ou CC** : à saisir par code EPSG dans chaque projet ; par défaut, UTM automatique.
- **Repère des coordonnées** : tout est enregistré et exporté comme « WGS84 (EPSG:4326) ». Or une
  position RTK est dans le repère de **la base** : RGF93 v2b (ETRF2000) pour les bases Centipède et
  RTK Community. L'étiquette est fausse. Une base en ITRF2020 donnerait des positions décalées
  d'environ 1 m en 2026, sans que rien ne le signale.
- **Centre de phase de l'antenne du rover** : seule la hauteur d'instrument est retirée. L'écart
  entre le point de référence de l'antenne (ARP) et son centre de phase (PCO, quelques centimètres
  en hauteur) n'est pas pris en compte. SW Maps ne corrige que celui de la base, pour les
  récepteurs u-blox, d'après le modèle d'antenne annoncé dans le RTCM.

### 2.3 Rien ne relie le relevé au réseau de bases

- Point de montage choisi à la main, sur la carte Centipède : pas de base la plus proche ni de base
  virtuelle (VBS) automatiques.
- Rien sur la santé de la base : base en panne, déplacée, coordonnée corrigée, flux dégradé. Un
  relevé peut être fait sur une base fausse sans le savoir. Le hub RTK Community a ces informations
  (événements `base_degraded`, corrections de coordonnées, contrôle croisé), SW Maps ne peut pas
  les recevoir.
- Pas de traçabilité de la base : le point enregistré ne dit pas quelle base, quelle coordonnée de
  base ni quel repère ont servi. On ne peut donc pas recalculer après une correction de la base.
- Données brutes enregistrées pour le post-traitement, mais sans lien avec une base archivée. Le hub
  RTK Community sait faire du post-traitement (PPK) avec ses bases archivées.

### 2.4 Contrôle de la qualité incomplet

- La précision minimale et l'âge des corrections n'existent que depuis septembre 2026. Il manque :
  - « fixe seulement » explicite ;
  - un nombre minimal d'époques fixes ;
  - le rejet d'une moyenne trop dispersée ;
  - une alerte si la solution retombe en flottant pendant la moyenne.
- Pas de contrôle sur point connu (mesurer une borne, comparer à sa coordonnée, garder l'écart dans
  le relevé), pas de double mesure d'un même point à des moments différents.
- Pas de rapport de qualité par point lisible sur le terrain (épreuve d'un relevé pour un client
  ou une collectivité).

### 2.5 Implantation et calculs

- Implantation de points et de lignes, mais avis d'utilisateurs (septembre 2026) : boussole
  fausse, carte qui saute, zoom absent pendant l'implantation.
- Pas de calcul de points (gisement et distance depuis un point mesuré, intersection) ni de calage
  local sur des points connus : l'utilisateur d'un acte de bornage doit tout calculer ailleurs
  (forum SparkFun, janvier 2026).

### 2.6 Terrain

- Prise de photos lourde : la caméra se ferme après chaque photo, d'où des gestes en plus.
- Carte floue par défaut (qualité « moyenne »), boutons de trace peu clairs.
- Fonds IGN (plan, photographies aériennes, cadastre) non proposés : il faut connaître et saisir
  l'adresse WMTS de la Géoplateforme.

## 3. Ce qu'on en retient pour Rover de RTK Community

| Manque de SW Maps | Réponse prévue |
| --- | --- |
| Fermé, régressions, dépendance | Libre (même licence que le dépôt), calculs dans `rover-core`, testés, lisibles |
| Récepteur non partagé | Rover de RTK Community tient le récepteur et redistribue : NMEA en TCP (QField, QGIS), position fictive (SW Maps), et le relevé intégré |
| RAF20 à la main, géoïde du récepteur | Grille RAF20 (IGN, Licence Ouverte) livrée ; altitude NGF-IGN69 affichée partout, avec sa source |
| Lambert à saisir par EPSG | Lambert-93 et CC42 à CC50 au choix, CC de la zone proposée d'office |
| Étiquette « WGS84 » fausse | Repère de la base connu (hub) et écrit dans chaque point ; Lambert seulement si la base est en RGF93 v2b, sinon avertissement (ITRF2020 → ETRF2000 en lot suivant) |
| PCO de l'antenne du rover ignoré | Hauteur d'instrument jusqu'à l'ARP + PCO de l'antenne choisie (lot suivant) |
| Base inconnue du relevé | Base, coordonnée et repère de la base, âge des corrections enregistrés avec chaque point ; alerte du hub affichée pendant la mesure |
| Qualité | Fixe seulement, nombre d'époques, dispersion maximale, arrêt si la solution retombe ; rapport par point ; contrôle sur point connu (lot suivant) |
| Implantation | Distance, direction et écarts Est/Nord en Lambert, carte fixe orientée nord, zoom libre ; boussole seulement à titre indicatif |
| Fonds | Plan IGN, photographies aériennes et cadastre de la Géoplateforme proposés d'office, OSM ; cache hors ligne |
| Exports | GeoPackage (natif), GeoJSON, CSV en Lambert + NGF ; Shapefile, KML, DXF ensuite |

À égaler plus tard (hors premier lot) : photos, son, vidéo, gabarits partagés, PDF géoréférencés,
MBTiles, iOS.
