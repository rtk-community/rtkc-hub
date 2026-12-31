# Coordonnées RGF93 et altitudes NGF envoyées aux récepteurs (messages RTCM de transformation)

> **État : code prêt, rien n'est diffusé.** L'option est désactivée par défaut. Aucun message
> n'a encore été essayé sur un vrai récepteur ni sur un vrai flux. Ne l'activez sur un flux
> client qu'avec l'accord de la personne responsable de la base, après les vérifications de la fin de ce document.

## À quoi ça sert

Un récepteur RTK calcule sa position dans le repère des coordonnées de la base. Pour obtenir
directement des coordonnées **RGF93 v2b**, en **Lambert-93** (ou CC42 à CC50) et des
**altitudes NGF**, il faut d'habitude configurer le carnet de terrain à la main.

La norme RTCM 3 prévoit des messages qui transportent ces réglages dans le flux de corrections,
comme le font Leica Spider ou Trimble Pivot :

| Message | Contenu | Envoyé |
| --- | --- | --- |
| **1021** | changement de repère (Helmert à 7 paramètres) : repère du réseau → RGF93 v2b | toujours |
| **1026** | projection Lambert conique (Lambert-93, CC42 … CC50) | toujours |
| **1023** | grille de 16 points autour de la base pour passer de la hauteur à l'altitude NGF | si une grille du géoïde est configurée |

Le hub les ajoute au flux d'un **relais transformateur** (le flux republié sous un autre nom,
par exemple `BASE_C`), toutes les 30 secondes par défaut.

- **Base en ITRF2020** : le 1021 contient la transformation ITRF2020 → ETRF2000 (EPSG 10586),
  recalculée à chaque envoi parce qu'elle change avec le temps (2,5 cm par an environ).
- **Base en RGF93 v2b** (cas le plus courant) : le 1021 est une transformation nulle ; il sert
  seulement à nommer le repère et à annoncer la projection et la grille.

Le repère d'une base est celui de sa fiche (`ref_frame`), écrit avec sa première position : celui du
réseau à ce moment (`REF_FRAME`, ETRF2000 par défaut), sauf si un autre est choisi. Le hub suppose que la position diffusée dans le 1005 de la base est bien
dans ce repère.

## Activer sur un mountpoint

L'option se règle dans les règles JSON d'un relais transformateur (back-office, ou
`PATCH /api/v1/transforms/{id}`) :

```json
{
  "position_from_reference": true,
  "coordinate_transformation": {
    "interval_s": 30,
    "projection": "lambert93",
    "ngf_heights": false
  }
}
```

| Réglage | Valeurs | Défaut |
| --- | --- | --- |
| `interval_s` | 5 à 600 secondes entre deux envois | 30 |
| `projection` | `lambert93`, `cc42` … `cc50` (ou leurs codes EPSG) | `lambert93` |
| `ngf_heights` | `true` : ajoute le 1023 (altitudes NGF) | `false` |
| `grid_extent_deg` | largeur totale de la grille du 1023 (3 pas entre points), 0,02 à 0,5 degré | 0,02 (environ 2,2 km × 1,5 km) |
| `rotation_convention` | `coordinate_frame` (convention de la norme) ou `position_vector` (essai) | `coordinate_frame` |
| `height_indicator` | DF151 forcé, 0, 1 ou 2 (essai, voir « Limites ») | 0 sans grille, 1 avec |
| `geoid_sign_reversed` | `true` : le 1023 porte +N au lieu de −N (essai) | `false` |
| `system_id` | numéro du jeu de paramètres (0 à 255) | 0 |

Sans `coordinate_transformation`, rien ne change : les relais existants ne sont pas touchés.
La base source doit avoir une position de référence (le relais attend sinon). Aucune migration
de base de données n'est nécessaire : le réglage vit dans le JSON des règles.

### Altitudes NGF (1023)

Il faut une grille du géoïde, par exemple **RAF20** de l'IGN (Licence Ouverte 2.0), déjà
convertie dans le dépôt : `espace-rover/releve/data/raf20.bin` (format MGRD, voir
`espace-rover/releve/data/LISEZMOI.md`). Le service `transform` la lit au démarrage dans le
fichier indiqué par la variable `RTCM_TRANSFO_GEOIDE`. Formats acceptés : MGRD (`.bin` du dépôt)
ou texte, une ligne `latitude longitude N` par nœud d'une grille régulière.

Le fichier n'est pas dans l'image Docker : il faut le monter dans le conteneur `transform` et
déclarer la variable. **Pas encore fait dans `docker-compose.yml`**, parce que la PR #45
(durcissement des services) modifie ce fichier : à ajouter après sa fusion, au service
`transform`, la variable `RTCM_TRANSFO_GEOIDE: /var/lib/hub/geoide/raf20.bin` et le volume en
lecture seule `./data/geoide:/var/lib/hub/geoide:ro` ; le propriétaire copie alors
`espace-rover/releve/data/raf20.bin` dans `./data/geoide/` sur le serveur. Sans grille, un
relais qui demande `ngf_heights` reste en erreur avec un message clair.

**Géométrie de la grille.** Le hub suit l'article de Jäger et Kälber (voir « Sources ») :
origine du message au **centre** de la grille (la base), champ « étendue » = **pas entre deux
points voisins** (largeur / 3), points numérotés de la rangée nord à la rangée sud, d'ouest en
est. C'est une source unique, à confirmer par la norme et sur un récepteur.

**Taille de la grille.** Si un récepteur place les 16 points autrement que le hub, son altitude peut se tromper d'au plus l'**écart crête à crête** du
géoïde sur les 16 points ; le relais l'écrit dans son journal au démarrage
(« écart crête à crête de −N … m »). D'où une grille petite par défaut, 0,02° : mesuré sur
RAF20, l'écart vaut 1,4 à 1,8 cm dans les plaines (Paris, Lille, Nantes, Toulouse), 2 à 6 cm
dans la plupart des régions, et jusqu'à 25 cm là où le géoïde varie vite (Alpes, Pyrénées,
Massif central, Côte d'Azur). Avec 0,1° (ancien défaut), les écarts sont cinq fois plus grands
et le message est même impossible dans ces régions (« réduisez l'étendue »). Contrepartie : hors
de la grille (au-delà d'environ 1,1 km au nord et au sud, 0,75 km à l'est et à l'ouest de la
base), le récepteur n'a plus d'altitude NGF. Une fois la géométrie vérifiée sur un point connu
(voir la check-list), `grid_extent_deg` peut être relevé.

## Précision

- Changement de repère : écart au calcul de référence (EPSG 10586) inférieur à 1 mm, arrondis
  du message compris. Un message vieux d'un jour s'écarte de 0,07 mm ; avec un envoi toutes les
  30 s, l'écart est nul en pratique.
- RGF93 v2b est ETRF2000 à l'époque 2019.0 : en France métropolitaine, les vitesses
  résiduelles (moins de 1 mm par an) sont négligées, soit quelques millimètres d'écart.
- Projection : écart aux valeurs de PROJ (logiciel de référence) inférieur à 1 mm.
- Altitudes : la grille de 16 points reproduit le géoïde aux nœuds au millimètre ; entre les
  nœuds, l'écart dépend du relief (interpolation sur une maille de 500 à 750 m par défaut).

## Limites

- **Beaucoup de récepteurs ignorent ces messages**, ou n'en lisent qu'une partie (souvent 1021
  et 1025/1026 sans le 1023). Le carnet de terrain doit aussi être réglé pour « utiliser le
  système de coordonnées diffusé ».
- La norme RTCM 10403.3 n'a pas pu être consultée directement. La taille de chaque champ a été
  vérifiée avec deux programmes indépendants (rtcm-rs et pyrtcm) ; le sens des codes a été
  recoupé avec des sources ouvertes (détail en tête de `crates/gnss-engine/src/frames/rtcm.rs`).
- **Confirmé** par ces sources :
  - convention des rotations du 1021 : « coordinate frame » (définition de la norme, identique
    à la méthode EPSG 1032 ; matrice de Jäger et Kälber p. 10 ; fiche de Hong Kong), donc
    rotations d'EPSG 10586 envoyées avec le signe opposé ;
  - DF150 = 0, formule de Helmert approchée (Trimble SSI, openNTRIP, Topcon) ;
  - DF170 = 4, Lambert conique à deux parallèles, dans le 1026 (gpsd, openNTRIP) ;
  - résolutions des champs, dont l'échelle DF162 à 0,00001 ppm (gpsd, rtcm-rs, openNTRIP,
    arrondis de la fiche de Hong Kong) ;
  - 1023 : grille de 4 × 4 points, interpolation bilinéaire, résidus **ajoutés** (gpsd,
    pyrtcm, articles de présentation de RTCM 3.1).
- **Source unique, à confirmer par la norme** : géométrie de la grille du 1023 (origine au
  centre, pas entre points, rangées du nord au sud ; Jäger et Kälber, fig. 2.1 p. 7, fig. 2.2
  p. 8 et p. 13). L'API Trimble (`getGridAreaLatSpacing`) va dans le même sens pour le pas.
  Erreur possible en cas d'autre lecture : de l'ordre de l'écart crête à crête (voir plus haut).
- **Contradictoire entre sources** : DF151 (indicateur de hauteur). gpsd, Trimble SSI et
  Septentrio : 1 = hauteurs physiques du système cible, 2 = du système source. Jäger et Kälber
  (p. 10-11) : 2 = les résidus de hauteur de la grille représentent le géoïde (H = h − N). Le
  hub envoie 1 avec la grille ; `height_indicator` permet d'essayer 2. Le signe du géoïde est
  aussi un piège connu (certains carnets, comme SurvCE de Carlson, ont une case pour
  l'inverser) : `geoid_sign_reversed` permet d'essayer l'autre signe.
- **Non tranché** :
  - DF148 (liste des messages utilisés) : le 1023 est mis sur le premier bit transmis, comme le
    suggère une copie de la norme ; openNTRIP fait l'inverse. Sans conséquence connue ;
  - origine de la zone de validité : centre probable (Jäger et Kälber p. 7, openNTRIP), coin
    possible (Topcon). La zone est construite pour contenir la base dans les deux cas (origine
    à 2° au sud-ouest de la base, étendue 8°, sous le maximum de 9,1° du champ).
- La Corse (RAC23, NGF-IGN78) et l'outre-mer ne sont pas traités.

### Sources

- R. Jäger et S. Kälber, « The new RTCM 3.1 Transformation Messages », GEOS 2008
  (https://www.geowild.hr/wp-content/uploads/2011/09/RTCM31.pdf) ; le premier auteur était
  membre du groupe de travail RTCM sur ces messages (2004-2007). Pages utiles : 7 et 8 (zone
  de validité, figures de la grille), 10 (matrice de rotation, éq. 2b), 10-11 (DF151), 13
  (numérotation des points).
- Fiche des 7 paramètres de Hong Kong, utilisée pour son 1021 (https://www.geodetic.gov.hk).
- EPSG, méthode 1032 « Coordinate Frame rotation ».
- Décodeurs et documentations : gpsd, rtcm-rs, pyrtcm, en-têtes de l'API Trimble SSI,
  documentation Septentrio (bloc SBF RTCMDatum), documentation Topcon, openNTRIP.

## Avant toute mise en service (avec le propriétaire)

1. Créer un relais **de test** (mountpoint non publié aux clients) avec l'option activée.
2. Y connecter un récepteur qui lit ces messages, en mode « système diffusé ».
3. Comparer sur un **point connu** (repère IGN, borne géodésique) : coordonnées Lambert-93 et
   altitude NGF lues sur le carnet contre la fiche du point. Écart attendu : quelques
   centimètres au plus (précision RTK).
4. Rotations : le défaut est `coordinate_frame` (convention de la norme). Si l'écart est
   d'environ 1 m en plan avec une base ITRF2020, essayer
   `"rotation_convention": "position_vector"` et le noter : ce récepteur lit l'autre signe.
5. Altitude (si `ngf_heights`) : sur un repère de nivellement **dans la grille** (à moins de
   1 km de la base avec le réglage par défaut), comparer l'altitude NGF du carnet à la fiche.
   - Écart d'environ 2 × N (près de 100 m en France) : signe du géoïde inversé ; essayer
     `"geoid_sign_reversed": true`, puis `"height_indicator": 2`, puis les deux.
   - Écart d'environ N (environ 50 m) : le récepteur ignore la grille ou l'indicateur de
     hauteur ; essayer `"height_indicator": 2`.
   - Écart de l'ordre de l'écart crête à crête du journal du relais : le récepteur lit la
     géométrie de la grille autrement.
   - Altitude juste : refaire l'essai avec une grille plus grande (`grid_extent_deg` 0,05 puis
     0,1) et un repère près du bord de la grille, avant de relever le réglage.
6. Noter le résultat dans le tableau ci-dessous.

### Compatibilité des récepteurs (à remplir avec le propriétaire)

| Récepteur / carnet | Version | 1021 | 1026 | 1023 | Résultat sur point connu | Date |
| --- | --- | --- | --- | --- | --- | --- |
| | | | | | | |
