# VBS+ sur données réelles : résultats

Mission « VBS+ sur données réelles » (branche `travail/reel`, empilée sur #311). Le banc qui a servi à
construire le VBS+, le PPP-RTK et le niveau de protection ne connaissait que des mesures simulées. Ici, il
rejoue les mesures de **vraies stations permanentes publiques**, avec pour vérité leurs coordonnées publiées.

Règles tenues : données publiques seulement (RGP de l'IGN, BKG), rangées hors de Git ; aucune connexion au
Raspberry Pi d'essai, à la station d'essai, à crtk.net ni à Centipède ; rien de modifié hors de `c_port/vbs-plus/`,
`c_port/ppp-rtk/`, `c_port/rover-integrite/` et `docs/` ; salle blanche (aucun code de vbsd lu).

## En bref

- **Le banc tourne sur de vraies mesures.** Trente stations du RGP (Alsace, Vosges, Lorraine), quatre jours
  de 2026 dont le plus agité de l'année pour l'ionosphère, 353 passages de référence, 3,1 millions
  d'époques-rover par voie, plus les pannes injectées et les essais de réglage.
- **À lire d'abord : le rover d'évaluation plafonne.** À 300 m d'une base, il ne fixe que 64 à 77 % des
  époques. Les taux ci-dessous comparent les voies entre elles ; ils ne disent pas ce qu'un UM980 fixerait.
- **Époques fixées** (14 novembre, deux constellations) : les stations virtuelles font mieux que la base
  seule jusqu'à 30 km (57 % contre 22 % à 10–15 km) ; le VBS+ égale le VRS, et le dépasse de 8 points à
  15–20 km. Au-delà de 30 km, plus rien ne fixe vraiment (en simulation : 83 à 92 %).
- **Pannes d'une base** : le VBS+ reste à 0 fausse fixation sur un saut ou une dérive en plan, là où les
  autres voies en ont des centaines à des milliers. La dérive lente en hauteur n'est pas détectée.
- **Le défaut trouvé** : sur le réel, la veille écarte à tort une base 1,4 à 2,1 fois par passage. C'est
  pourquoi, par temps calme, le VBS+ a plus de fausses fixations que le VRS chez les rovers à deux
  constellations (212 contre 78), le contraire du simulé.
- **Un réglage changé** : au bord du réseau, tout près d'une base, la proximité au lieu du plan en
  extrapolation (108 fausses fixations en moins, aucun passage pire).
- **Proposé, pas changé** : un filtre de veille moins nerveux (93 % de fausses alertes en moins), qui ne
  passe pas la règle « aucune fausse fixation de plus, passage par passage ».
- **Non confirmés par le réel** : la station d'état du PPP-RTK au-delà de 50 km (jamais servie), le terme
  d'altitude, l'utilité de la garde de courbure sur ce réseau. **Confirmés** : la limite de 50 km, la
  réparation des sauts de cycle, le niveau de protection (risque tenu).

| Partie | État |
|---|---|
| 1. Données | faite (§ 1) |
| 2. Outil RINEX → scène du banc | faite (§ 2) |
| 3. Rejeu, rovers tour à tour et jackknife | fait pour quatre jours (§ 3) |
| 4. Pannes injectées | fait (§ 4) |
| 5. Réétalonnage | fait (§ 5) |
| 6. Bilan simulé / réel | fait (§ 6) |

## 1. Les données

### 1.1 Sources et licences

Tout est dans `donnees-reelles/` (ignoré par Git, 4,3 Go). Le script
`c_port/vbs-plus/reel/telecharger.sh` refait le téléchargement à l'identique.

| Fichiers | Source | Licence | Dossier local |
|---|---|---|---|
| Mesures à 1 s, RINEX 3.04 par quarts d'heure (`*_15M_01S_MO.crx.gz`) | RGP, IGN : `rgpdata.ign.fr/pub/data_v3/AAAA/JJJ/data_1/` | données publiques de l'IGN, Licence Ouverte 2.0 (**à vérifier** : le site qui porte la mention n'est pas dans les hôtes autorisés) | `obs/AAAA/JJJ/` |
| Mesures à 1 s, RINEX 2.11 par heures (`*.AAd.Z`) | RGP, IGN : `rgpdata.ign.fr/pub/data/AAAA/JJJ/data_1/` | idem | `obs/AAAA/JJJ/` |
| Mesures à 30 s d'une station sur toute l'année (choix des jours) | RGP, IGN : `…/data_v3/2026/JJJ/data_30/` | idem | `balayage/` |
| Coordonnées : combinaison hebdomadaire du RGP, repère IGS14, à l'époque de la semaine (`IGS14_*.CRD`) | RGP, IGN : `rgpdata.ign.fr/pub/products/coordinates/weekly_rapid/AAAA/JJJ/` | idem | `coord/` |
| Éphémérides radiodiffusées, fichier journalier combiné (`BRDC00IGS_R_*_MN.rnx.gz`) | IGS, copie du BKG : `igs.bkg.bund.de/root_ftp/IGS/BRDC/` | données de l'IGS, libres d'accès (CC BY 4.0, **à vérifier**) | `nav/` |
| Antennes : `igs20.atx` | IGS, copie du BKG : `igs.bkg.bund.de/root_ftp/IGS/station/general/` | idem | `antennes/` |

Serveurs : `rgpdata.ign.fr` et `igs.bkg.bund.de` ont répondu sans refus ; `igs.gnsswhu.cn` refusait la
connexion le 22/11/2026 et n'a pas servi (rien n'y manquait). Deux téléchargements à la fois au plus.

### 1.2 Ce que l'archive du RGP contient (constaté le 22/11/2026)

- `data_v3/…/data_30` : RINEX 3 à 30 s, toutes les dates, environ 150 stations ;
- `data_v3/…/data_1` : RINEX 3 à 1 s, **seulement les dernières semaines** (rien avant l'automne 2026) ;
- `data/…/data_1` : RINEX 2.11 à 1 s, toutes les dates, environ 490 stations (stations de l'IGN et stations
  des réseaux partenaires).

Le banc travaille à 1 s (la cadence d'un service temps réel). Les jours récents se lisent donc en RINEX 3
pour les stations de l'IGN ; les jours anciens et les stations partenaires, en RINEX 2.11.

### 1.3 Le choix des jours, d'après les données

Une station (ENTZ, Entzheim) a été lue à 30 s pour chacun des 325 premiers jours de 2026, et un indice
d'agitation de l'ionosphère calculé sur ses phases GPS L1 et L2 (commande `vp_banc iono`) : la variation du
contenu électronique d'une époque à l'autre, et son écart-type sur cinq minutes (« ROTI », en TECU par
minute).

| Jour | Date | ROTI médian | ROTI à 95 % | Rôle |
|---|---|---:|---:|---|
| médiane de l'année | | 0,037 | 0,236 | |
| 020 | 20 janvier 2026 | **0,069** | **0,530** | **jour agité** : le plus fort de l'année sur les deux indices (les 19 et 21 janvier le sont aussi) |
| 013 | 13 janvier 2026 | 0,036 | 0,240 | jour calme de la même semaine, mêmes fichiers, pour comparer |
| 318 | 14 novembre 2026 | 0,036 | 0,248 | jour calme, RINEX 3 (deux constellations partout) |
| 322 | 18 novembre 2026 | 0,040 | 0,289 | le plus actif des jours qui ont du RINEX 3 à 1 s (resté calme) |

Limite à dire : aucun jour vraiment agité n'existe en RINEX 3 à 1 s. Le jour agité est donc en RINEX 2.11,
où la plupart des stations n'ont que le GPS dans leurs fichiers (§ 2.4).

### 1.4 Le réseau : Alsace, Vosges, Lorraine

Trente stations du RGP (`c_port/vbs-plus/reel/alsace.stations`), dans un rectangle de 150 km sur 210 km, de
185 m à 1 237 m d'altitude. Huit bases espacées de 25 à 66 km de leur plus proche voisine ; les autres
stations servent de rovers, de 4 km à 86 km de la base la plus proche, dans le réseau, au bord et dehors.
Position en kilomètres à l'est et au nord de WLBH (Wangenbourg).

| Station | Rôle | Est, nord (km) | Altitude | Base la plus proche | Récepteur (novembre) |
|---|---|---:|---:|---|---|
| DRUL | base | −16, +55 | 389 m | BRM2 48 km | Trimble Alloy |
| BRM2 | base | +26, +33 | 199 m | WLBH 42 km | Trimble Alloy |
| WLBH | base | 0, 0 | 819 m | AUBU 25 km | Trimble NetR9 |
| DBMH | base | −73, +21 | 277 m | DRUL 66 km | Trimble Alloy |
| BAL2 | base | +14, −54 | 264 m | RIXH 25 km | Trimble Alloy |
| RIXH | base | +2, −75 | 367 m | BAL2 25 km | Trimble NetR9 |
| LUCE | base | −6, −108 | 742 m | RIXH 34 km | Trimble Alloy |
| AUBU | base (novembre), rover (13 janvier) | −11, −22 | 1 152 m | WLBH 25 km | Trimble NetR9 |
| GRMR | base (janvier), rover (novembre) | −35, −38 | 734 m | AUBU 29 km | Septentrio PolaRx5 |
| MULH | rover | −2, −75 | 298 m | RIXH 4 km | Septentrio PolaRx5 |
| STJ9 | rover | +25, +23 | 237 m | BRM2 10 km | Trimble NetR9 |
| SARL | rover | −24, +65 | 275 m | DRUL 12 km | Spectra SP90M |
| NESF | rover | −23, −15 | 431 m | AUBU 13 km | Trimble Alloy |
| EOST, INSA, ETOI | rovers (à 0,3 et 1,1 km les uns des autres) | +30, +18 | 213 m | BRM2 15 km | Trimble NetR9, PolaRx5, Leica GR30 |
| ERCK | rover | +1, +51 | 296 m | DRUL 18 km | Trimble NetR9 |
| ENTZ | rover | +21, +15 | 204 m | BRM2 19 km | Leica GR50 |
| DRUS | rover (bord est) | +44, +39 | 185 m | BRM2 19 km | Septentrio PolaRx5 |
| NACY | rover (bord ouest) | −89, +32 | 387 m | DBMH 20 km | Septentrio PolaRx5 |
| TANZ | rover | +8, −18 | 232 m | WLBH 20 km | Spectra SP90M |
| CHRE | rover (bord ouest) | −79, −5 | 340 m | DBMH 27 km | Septentrio PolaRx5 |
| MAKS | rover (novembre) | −24, −54 | 1 237 m | RIXH 34 km | Trimble NetR9 |
| MNBL | rover (bord sud) | −40, −102 | 413 m | LUCE 35 km | Trimble Alloy |
| MIRE | rover (dehors, ouest) | −91, −13 | 351 m | DBMH 39 km | Trimble Alloy |
| ISLD | rover (dehors, sud) | −56, −106 | 348 m | LUCE 51 km | Spectra SP90M |
| DOCO | rover (dehors, nord-ouest) | −105, +80 | 296 m | DBMH 68 km | Topcon NET-G5 |
| FOUG | rover (dehors, sud-ouest) | −73, −59 | 335 m | AUBU 72 km | Spectra SP90M |
| VSOU | rover (dehors, sud-ouest) | −87, −88 | 280 m | LUCE 85 km | Trimble Alloy |
| THNV | rover (dehors, nord) | −87, +105 | 212 m | DBMH 86 km | Trimble Alloy |

Volumes : 2 366 fichiers de mesures pour les deux jours de janvier, 3 373 pour les deux jours de novembre
(3,0 Go), sans fichier refusé par les serveurs. Trous constatés, gardés tels quels (une base qui manque est
une base muette, c'est la vie d'un réseau) : AUBU presque absente le 20 janvier, WLBH absente 5 heures ce
jour-là, RIXH absente une partie des 14 et 18 novembre.

### 1.5 La vérité

Coordonnées de la combinaison hebdomadaire du RGP, repère IGS14. **Chaque jour rejoué prend la combinaison
de sa propre semaine**, donc des coordonnées déjà à l'époque des mesures, sans vitesse à appliquer :

| Jour rejoué | Fichier de coordonnées | Époque de la combinaison |
|---|---|---|
| 13 janvier 2026 | `coord/IGS14_2026-013.CRD` | 13 janvier 2026 |
| 20 janvier 2026 | `coord/IGS14_2026-020.CRD` | 20 janvier 2026 |
| 14 novembre 2026 | `coord/IGS14_2026-318.CRD` | 18 novembre 2026 (semaine du 15 au 21) |
| 18 novembre 2026 | `coord/IGS14_2026-322.CRD` | 17 novembre 2026 |

Les jours de janvier ne sont donc **pas** jugés sur les coordonnées de novembre. Ce que cela aurait changé,
mesuré en comparant les deux fichiers :

| D'une combinaison à l'autre | Déplacement de chaque station | Entre stations voisines (moins de 70 km), plan | …hauteur |
|---|---|---|---|
| 13 janvier → 18 novembre (dix mois) | 15 à 30 mm (le mouvement de la plaque) | médiane 3,5 mm ; 95 % sous 9 mm ; pire 13 mm | médiane 4,0 mm ; 95 % sous 11 mm ; pire 15 mm |
| 13 janvier → 20 janvier (une semaine) | 0,5 à 5 mm | médiane 0,9 mm ; 95 % sous 3,5 mm ; pire 6 mm | médiane 1,3 mm ; 95 % sous 4,6 mm ; pire 6 mm |
| 18 novembre → 17 novembre (semaines qui se recouvrent) | 0,6 à 10 mm | médiane 1,8 mm ; 95 % sous 6 mm ; pire 7 mm | médiane 3,1 mm ; 95 % sous 10,5 mm ; pire 15,5 mm |

Lecture. Le mouvement de la plaque est le même pour deux stations voisines à moins d'un demi-millimètre par
an près : il n'explique pas les écarts relatifs. Ce qu'on voit entre voisines est le **bruit des
combinaisons hebdomadaires elles-mêmes** : un à quatre millimètres en médiane d'une semaine à l'autre, et
jusqu'à un centimètre en hauteur pour une paire sur vingt. La vérité de ce rapport est donc connue à
quelques millimètres près en relatif, pas au millimètre : c'est petit devant les seuils d'une fausse
fixation (5 cm en plan, 10 cm en hauteur), mais ce n'est pas nul devant les écarts-types mesurés (7 à
10 mm en plan).

Contrôle : la position approchée écrite dans l'en-tête des fichiers de mesures (RGF93) est à 0,94–0,97 m de
ces coordonnées pour toutes les stations, ce qui est l'écart attendu entre le RGF93 et un repère mondial en
2026. Les marées terrestres ne sont pas corrigées : elles sont presque égales pour deux stations à moins de
100 km (quelques millimètres d'écart).

## 2. L'outil : des fichiers RINEX à la scène du banc

Code : `c_port/vbs-plus/banc/vp_reel.[ch]`, `banc/vp_rinex2.c`, `src/vp_gz.c`. Essais :
`tests/t_reel.c` (8). Fuzz : `fuzz/fz_reel.c`.

### 2.1 Ce qui existait, ce qui a été écrit

Les modules portés de `c_port/` (non modifiés) lisent déjà le RINEX 3 et 4, la compression Hatanaka 3.0, les
éphémérides RINEX et les antennes ANTEX. Ont été écrits ici, sans outil extérieur :

| Lecteur | Pour | Vérification |
|---|---|---|
| gzip (RFC 1951 et 1952) | fichiers `.gz` | rend octet pour octet la même chose que le `gzip` du système sur un fichier réel de 3,7 Mo ; CRC et longueur contrôlés |
| « .Z » (LZW de `compress`) | fichiers horaires du RGP | idem sur un fichier réel de 2 Mo |
| Hatanaka 1.0 et RINEX 2.11 | fichiers à 1 s des jours anciens et des stations partenaires | la même station, la même heure, lue en RINEX 2.11 et en RINEX 3 : codes égaux à 1 cm, phases égales à 0,002 cycle, à une constante connue près (ci-dessous) |
| coordonnées « CRD » | vérité | — |

Écart constant entre les deux formats, mesuré sur ENTZ (Leica GR50) : +0,25 cycle sur GPS L5 et Galileo E5,
−0,5 cycle sur Galileo E1. Ce sont exactement les « décalages de phase » annoncés dans l'en-tête du RINEX 3 :
le RINEX 3 aligne les phases, le RINEX 2.11 ne le fait pas. Une constante par récepteur, par système et par
bande disparaît dans les différences entre satellites : elle est sans effet (vérifié : le rover lu dans l'un
ou l'autre format fixe pareil, 92,0 % et 92,0 %). Par prudence, une station n'est jamais lue dans les deux
formats au cours d'un même passage.

### 2.2 Ce que la scène réelle fait de plus que la scène simulée

1. **Antenne nulle au repère.** Hauteur d'antenne, décalage et variation du centre de phase (ANTEX) sont
   retirés du code et de la phase de chaque station : un service de station virtuelle fait ce travail avant
   d'interpoler (sa station virtuelle annonce une antenne nulle). Les douze modèles d'antenne du réseau sont
   tous dans `igs20.atx`. Mesuré sur un rover à antenne différente de sa base (STJ9, 10 km) : 66,6 % d'époques
   fixées avec la correction, 26,4 % sans.
2. **Mêmes signaux que le simulateur.** GPS L1 C/A, L2 P(Y), L5 ; Galileo E1, E5a, E5b ; les variantes d'un
   même signal (voie pilote ou voie combinée, « Q » ou « X ») portent un seul nom. GLONASS et BeiDou ne sont
   pas rejoués (le banc ne les a jamais simulés). Le rover n'a que deux fréquences (GPS L1 + L2, Galileo
   E1 + E5b), comme dans la scène simulée (`--rover-complet` les lui rend toutes).
3. **Masque de 5°** et satellites sans éphéméride saine retirés, comme dans le simulateur.
4. **Grille d'une seconde.** Une station sans mesure à une époque est muette à cette époque ; une base sans
   aucun fichier est muette tout le passage ; un rover sans fichier est refusé.
5. **Temps de verrouillage reconstruit.** Un RINEX n'en porte pas : il repart de zéro à chaque saut annoncé
   par le récepteur et à chaque absence du signal, comme le ferait un flux RTCM.
6. **Pannes.** L'azimut et l'élévation de chaque satellite accompagnent les mesures : les pannes des
   scénarios du banc (saut ou dérive d'une base, base muette, saut de cycle, signal faux, sauts semés)
   s'injectent sur les mesures réelles par le même code que sur les mesures simulées. Une station
   témoin réelle se déclare avec `--temoin-reel` (le dernier rover de la liste).

Tout le reste (voies, rover d'évaluation, compteurs, options) est le code du banc, inchangé.

### 2.3 Preuve que le banc tourne pareil par les deux chemins

`vp_reel_exporter` écrit une scène simulée comme un dossier de données (RINEX 3, éphémérides, coordonnées,
antenne nulle). L'essai `une_scene_ecrite_en_fichiers_est_relue_a_l_identique_et_se_joue_pareil` l'écrit, la
relit par le chemin des fichiers, compare plus de 20 000 mesures (égales à l'arrondi du RINEX, un
demi-millimètre), puis joue les deux scènes : mêmes époques notées, aucune fausse fixation, et un nombre
d'époques fixées égal à 6 % près sur chaque voie.

### 2.4 Ce que les fichiers réels ont appris

- **RINEX 2.11 et phase L2.** Un RINEX 2.11 écrit « L2 » sans dire si la phase vient du L2 P(Y) ou du L2C.
  Un contrôle a été écrit pour le savoir (`vp_banc phases`) : entre deux stations proches aux coordonnées
  connues, la phase de chaque satellite doit retomber sur un nombre entier de cycles. Passé sur 24 paires de
  stations : toutes cohérentes, sauf une station (ETOI, Leica GR30), dont la phase L2 des satellites suivis en
  L2C est décalée d'un quart de cycle, exactement. Confirmé contre le RINEX 3 de la même station. Corrigé à
  la lecture pour ce récepteur ; après correction, le contrôle donne 0,00.
- **Peu de Galileo en janvier.** Dans les fichiers RINEX 2.11 de janvier, 8 stations sur 29 ont Galileo ; les
  autres n'ont que le GPS (et GLONASS, non rejoué). Les jours de janvier sont donc, pour l'essentiel, des
  jours « GPS seul ».
- **Sauts annoncés.** Les récepteurs réels annoncent beaucoup de pertes de verrouillage sur les satellites
  bas (une station : 1 400 en une heure sur un seul satellite qui se levait). Le simulateur n'en fait pas.
- **Stations inégales.** À distance égale, deux stations ne fixent pas pareil : STJ9, à 10 km de sa base,
  fixe bien moins que ENTZ à 19 km, en janvier comme en novembre. Le site compte (masques, multitrajet).

### 2.5 Commandes

```sh
cd c_port/vbs-plus
sh reel/telecharger.sh donnees-reelles/ reel/alsace.stations 2026-318 2026-020
build/gcc-14/vp_banc iono FICHIER…                       # indice d'agitation de l'ionosphère
build/gcc-14/vp_banc comparer FICHIER FICHIER            # deux lectures de la même station
build/gcc-14/vp_banc phases DOSSIER 2026-01-13 02:00 3600 EOST ETOI   # contrôle des phases entre deux stations
build/gcc-14/vp_banc jouer --reel DOSSIER --date 2026-11-14 --heure 09:45 \
    --stations DRUL,BRM2,WLBH,DBMH,BAL2,RIXH,AUBU --rovers ENTZ,STJ9 --scenario calme \
    --sortie passage.txt --journal                       # un passage ; toutes les options de « jouer » valent
sh reel/campagne.sh DOSSIER reel/alsace-novembre.passages 2026-11-14 resultats/reel-ref "00 02 04"
```

## 3. Le rejeu

Scripts : `c_port/vbs-plus/reel/campagne.sh` (les passages d'une liste, pour un jour et des heures),
`reel/alsace-novembre.passages` et `reel/alsace-janvier.passages` (les listes), `reel/bilan.py` (tableaux,
comparaison passage par passage), `reel/journaux.py` (dépouillement des journaux). Les réglages sont ceux
livrés par le VBS+ (#302), sans rien changer.

Un passage : 15 minutes de chauffe du réseau, puis une heure notée, sept bases, un à huit rovers, les quatre
voies (base seule, VRS, VBS, VBS+) servies au même rover d'évaluation. Fausse fixation : époque fixée à plus
de 5 cm en plan ou 10 cm en hauteur de la coordonnée publiée. Les rovers sont rangés en trois familles, pour
ne pas mélanger des récepteurs différents :

- **tour à tour, deux constellations** (`gal-`) : rovers dont les fichiers ont GPS et Galileo, comme le rover
  de la scène simulée ;
- **tour à tour, GPS seul** (`gps-`) : stations partenaires, dont les fichiers n'ont que le GPS ;
- **jackknife** (`jk-`) : chaque base du réseau, retirée et servie comme un rover par les sept autres.

| Jour | Heures notées | Passages | Époques-rover par voie |
|---|---|---:|---:|
| 14 novembre 2026 (calme, RINEX 3) | 12 (une sur deux) | 140 | 1 281 600 |
| 13 janvier 2026 (calme, RINEX 2.11) | 6 (une sur quatre) | 72 | 604 800 |
| 20 janvier 2026 (agité, RINEX 2.11) | 6 (une sur quatre) | 71 | 601 200 |

Quatre passages du jackknife du 14 novembre n'ont pas d'objet (la station RIXH n'a pas de mesures à ces
heures), un du 20 janvier non plus.

### 3.1 Avant tout : le plafond du rover d'évaluation

Le rover d'évaluation est la ligne de base du dépôt, en cinématique, qui repart à froid toutes les dix
minutes. Mesuré dans le **meilleur cas** qui existe dans ce réseau (14 novembre, jour calme, base seule, six
heures par ligne de base) :

| Ligne de base | Rover | Époques fixées, base seule | Fausses | Départs à froid sans fixation | Écart-type plan / hauteur |
|---|---|---:|---:|---:|---:|
| EOST → INSA, 0,3 km | GPS seul | 77,3 % | 0 | 0 sur 36 | 8 / 12 mm |
| EOST → ETOI, 1,1 km | GPS et Galileo | 64,3 % | 0 | 0 sur 36 | 6 / 13 mm |

À 300 m d'une base, par temps calme, **le rover d'évaluation ne fixe que deux tiers à trois quarts des
époques**. Chaque départ à froid fixe, en une dizaine de secondes ; mais la fixation n'est pas tenue : elle
est revalidée à chaque époque, et perdue un quart à un tiers du temps. Avec ses trois fréquences
(`--rover-complet`), il fait moins bien encore (les deux lignes réunies : 70,8 % à deux fréquences, 60,8 %
à trois).

C'est une **limite du rover d'évaluation, pas du VBS+**, et elle **ne vaut pas pour un UM980** : un vrai
récepteur tient sa fixation à ces distances. Conséquences pour tout ce qui suit :

- les taux d'époques fixées se lisent **en relatif**, d'une voie à l'autre, avec ce plafond de 65 à 77 % en
  tête ; ils ne disent pas ce qu'un récepteur du commerce fixerait ;
- en simulation, le même rover fixait 79 à 82 % en base seule à moins de 10 km par temps calme : le plafond
  réel est plus bas que le plafond simulé ;
- les fausses fixations, elles, se comptent en absolu, mais une partie vient du rover lui-même (§ 3.5).

### 3.2 Le 14 novembre (jour calme, deux constellations)

Époques fixées / fausses fixations.

Rovers à deux constellations, tour à tour (24 passages) :

| Tranche | Époques par voie | Base seule | VRS | VBS | **VBS+** | VBS+ : écart-type plan / hauteur |
|---|---:|---:|---:|---:|---:|---:|
| 10–15 km | 43 200 | 21,6 % / 0 | 58,2 % / 0 | 58,6 % / 0 | **57,0 % / 90** | 10 / 21 mm |
| 15–20 km | 172 800 | 34,6 % / 0 | 39,9 % / 0 | 40,0 % / 0 | **48,1 % / 0** | 8 / 21 mm |
| 30–40 km | 43 200 | 4,3 % / 0 | 4,3 % / 0 | 4,7 % / 0 | **10,0 % / 62** | 24 / 40 mm |
| 75–100 km | 43 200 | 1,2 % / 4 | 1,2 % / 4 | 1,2 % / 4 | **0,0 % / 0** | – |
| **toutes** | 302 400 | 23,6 % / 4 | 31,9 % / 4 | 32,1 % / 4 | **37,1 % / 152** | 10 / 22 mm |

Jackknife (92 passages) :

| Tranche | Époques par voie | Base seule | VRS | VBS | **VBS+** | VBS+ : écart-type plan / hauteur |
|---|---:|---:|---:|---:|---:|---:|
| 20–30 km | 158 400 | 20,6 % / 37 | 32,7 % / 27 | 34,9 % / 27 | **34,3 % / 16** | 13 / 31 mm |
| 30–40 km | 43 200 | 2,8 % / 0 | 2,8 % / 0 | 7,4 % / 0 | **8,1 % / 1** | 23 / 24 mm |
| 40–50 km | 86 400 | 10,3 % / 41 | 10,3 % / 41 | 10,3 % / 41 | **8,8 % / 43** | 10 / 32 mm |
| 50–75 km | 43 200 | 3,8 % / 6 | 3,8 % / 6 | 3,8 % / 6 | **0,0 % / 0** | – |
| **toutes** | 331 200 | 13,4 % / 84 | 19,1 % / 74 | 20,8 % / 74 | **19,8 % / 60** | 13 / 31 mm |

Rovers GPS seul, tour à tour (24 passages) :

| Tranche | Époques par voie | Base seule | VRS | VBS | **VBS+** | VBS+ : écart-type plan / hauteur |
|---|---:|---:|---:|---:|---:|---:|
| 0–5 km | 43 200 | 29,1 % / 0 | 27,5 % / 0 | 78,5 % / 0 | **63,5 % / 62** | 14 / 18 mm |
| 10–15 km | 129 600 | 25,4 % / 262 | 25,4 % / 262 | 25,4 % / 262 | **21,4 % / 325** | 19 / 41 mm |
| 15–20 km | 129 600 | 21,4 % / 603 | 25,8 % / 436 | 25,8 % / 436 | **19,3 % / 396** | 18 / 41 mm |
| 20–30 km | 86 400 | 19,8 % / 291 | 19,8 % / 291 | 19,8 % / 291 | **16,5 % / 161** | 14 / 39 mm |
| 30–40 km | 86 400 | 9,1 % / 172 | 9,1 % / 172 | 9,1 % / 172 | **7,0 % / 175** | 18 / 42 mm |
| 50–75 km | 129 600 | 2,6 % / 219 | 2,6 % / 219 | 2,6 % / 219 | **0,0 % / 0** | – |
| 75–100 km | 43 200 | 4,8 % / 270 | 4,8 % / 270 | 4,8 % / 270 | **0,0 % / 0** | – |
| **toutes** | 648 000 | 16,0 % / 1 817 | 16,8 % / 1 650 | 20,2 % / 1 650 | **15,5 % / 1 119** | 17 / 36 mm |

Lecture.

- **Jusqu'à 30 km, avec deux constellations, les stations virtuelles font mieux que la base seule**, et
  nettement : 57 à 58 % contre 22 % à 10–15 km, 40 à 48 % contre 35 % à 15–20 km, 33 à 35 % contre 21 % à
  20–30 km. Le VBS+ est devant le VRS à 15–20 km (+8 points), à égalité ailleurs.
- **Au-delà de 30 km, plus rien ne fixe vraiment**, quelle que soit la voie (moins de 10 %). En simulation,
  les stations virtuelles fixaient 83 à 92 % de 20 à 50 km par temps calme. C'est l'écart le plus fort entre
  simulé et réel (§ 6).
- **Au-delà de 50 km, le VBS+ ne sert plus la phase** (code seul, réglage livré) : aucune époque fixée,
  aucune fausse fixation, là où la base seule en fait 4 à 270 selon la famille pour 1 à 5 % d'époques fixées.
- **Fausses fixations : le VBS+ en a plus que le VRS avec deux constellations** (212 contre 78, tour à tour
  et jackknife réunis), le contraire du banc simulé. Elles sont dans trois passages et ont trois causes
  trouvées (§ 3.5) : fausses alertes de la veille, rover de montagne servi par le plan des bases restantes,
  bord du réseau.
- **Avec le GPS seul, toutes les voies ont des fausses fixations**, par centaines : c'est le rover
  d'évaluation qui valide de mauvais entiers avec 5 à 7 satellites (§ 3.5). Le VBS+ en a le moins (1 119
  contre 1 650 et 1 817).

Le 18 novembre (second jour calme, six heures, 70 passages) confirme le 14 :

| Famille | Époques par voie | Base seule | VRS | VBS | **VBS+** |
|---|---:|---:|---:|---:|---:|
| deux constellations, tour à tour | 151 200 | 13,5 % / 0 | 24,3 % / 0 | 24,3 % / 0 | **24,4 % / 377** |
| jackknife | 172 800 | 12,1 % / 191 | 21,7 % / 251 | 22,1 % / 251 | **19,8 % / 162** |
| GPS seul | 273 600 | 15,8 % / 1 555 | 15,9 % / 1 347 | 15,9 % / 1 347 | **11,6 % / 710** |

Même lecture : stations virtuelles devant la base seule, VBS+ et VRS à égalité d'époques fixées, et des
fausses fixations propres au VBS+ chez les rovers à deux constellations (377 contre 0), un jour où la veille
écarte une base à tort 152 fois en 72 passages.

### 3.3 Janvier : un jour calme et le jour le plus agité de l'année

Mêmes stations, mêmes heures, mêmes fichiers (RINEX 2.11, GPS seul pour la plupart des stations), toutes
familles réunies.

13 janvier (calme), 72 passages :

| Tranche | Époques par voie | Base seule | VRS | VBS | **VBS+** | VBS+ : écart-type plan / hauteur |
|---|---:|---:|---:|---:|---:|---:|
| 0–5 km | 21 600 | 70,3 % / 0 | 75,8 % / 0 | 75,5 % / 0 | **79,2 % / 0** | 8 / 13 mm |
| 10–15 km | 64 800 | 35,6 % / 17 | 38,0 % / 17 | 38,0 % / 17 | **37,4 % / 0** | 10 / 23 mm |
| 15–20 km | 151 200 | 25,2 % / 145 | 27,3 % / 145 | 27,3 % / 145 | **26,4 % / 264** | 12 / 33 mm |
| 20–30 km | 86 400 | 44,6 % / 111 | 50,8 % / 80 | 50,6 % / 81 | **46,0 % / 62** | 16 / 32 mm |
| 30–40 km | 64 800 | 13,7 % / 462 | 13,7 % / 462 | 13,7 % / 462 | **14,6 % / 550** | 16 / 48 mm |
| 40–50 km | 86 400 | 22,4 % / 540 | 27,2 % / 387 | 27,2 % / 387 | **27,0 % / 204** | 12 / 29 mm |
| 50–75 km | 108 000 | 18,5 % / 334 | 18,5 % / 334 | 18,5 % / 334 | **0,0 % / 0** | – |
| 75–100 km | 21 600 | 4,6 % / 19 | 4,6 % / 19 | 4,6 % / 19 | **0,0 % / 0** | – |
| **toutes** | 604 800 | 27,2 % / 1 628 | 29,7 % / 1 444 | 29,6 % / 1 445 | **25,4 % / 1 080** | 13 / 30 mm |

20 janvier (agité), 71 passages :

| Tranche | Époques par voie | Base seule | VRS | VBS | **VBS+** | VBS+ : écart-type plan / hauteur |
|---|---:|---:|---:|---:|---:|---:|
| 0–5 km | 21 600 | 67,7 % / 0 | 76,4 % / 0 | 76,4 % / 0 | **84,5 % / 8** | 9 / 16 mm |
| 10–15 km | 64 800 | 22,5 % / 41 | 24,4 % / 41 | 24,4 % / 41 | **24,8 % / 17** | 15 / 25 mm |
| 15–20 km | 151 200 | 16,0 % / 98 | 17,5 % / 98 | 17,5 % / 118 | **18,1 % / 228** | 13 / 32 mm |
| 20–30 km | 86 400 | 19,9 % / 0 | 28,5 % / 0 | 28,3 % / 0 | **23,5 % / 0** | 11 / 27 mm |
| 30–40 km | 64 800 | 2,6 % / 26 | 2,6 % / 26 | 2,6 % / 26 | **2,9 % / 0** | 11 / 36 mm |
| 40–50 km | 82 800 | 6,6 % / 1 | 11,0 % / 1 | 11,3 % / 1 | **11,2 % / 25** | 11 / 24 mm |
| 50–75 km | 108 000 | 8,3 % / 12 | 8,3 % / 12 | 8,3 % / 12 | **0,0 % / 0** | – |
| 75–100 km | 21 600 | 0,1 % / 25 | 0,1 % / 25 | 0,1 % / 25 | **0,0 % / 0** | – |
| **toutes** | 601 200 | 14,4 % / 203 | 17,2 % / 203 | 17,2 % / 223 | **15,5 % / 278** | 12 / 26 mm |

Lecture.

- **L'agitation de l'ionosphère divise les époques fixées par deux** au-delà de 10 km, pour toutes les voies
  (27 à 30 % le jour calme, 14 à 17 % le jour agité) ; à moins de 5 km elle ne change rien (70 à 85 %).
- **Les stations virtuelles gardent leur avance sur la base seule le jour agité** là où un triangle existe
  (20–30 km : 28,5 % contre 19,9 % ; 40–50 km : 11 % contre 6,6 %).
- **Le jour agité a moins de fausses fixations que le jour calme** (203 à 278 contre 1 080 à 1 628) : le
  rover fixe moins, donc se trompe moins. Les fausses fixations du jour calme sont celles du rover GPS seul
  (§ 3.5).
- **La garde de courbure (8 cm) ne s'est jamais déclenchée**, ni le jour calme ni le jour le plus agité de
  l'année : aucune époque en mode dégradé pour courbure sur les deux jours de janvier, 22 époques-rover sur
  1,6 million le 14 novembre. Le champ d'erreurs de ce réseau est resté plan à mieux que 8 cm.

### 3.4 Ce que la veille a fait, sans aucune panne injectée

Dépouillement des journaux (`reel/journaux.py`).

| | 14 novembre (144 passages) | 13 janvier (72) | 20 janvier (72) |
|---|---:|---:|---:|
| Bases écartées par la veille | **237**, toutes pour « dérive » | 46 | 105 |
| Passages sans aucune base écartée | 11 | 33 | 7 |
| Signaux mis en quarantaine | 13 573 | 6 219 | 5 861 |
| Sauts de cycle réparés à l'entier / laissés marqués | 42 208 / 1 468 | 29 252 / 5 169 | 23 730 / 4 477 |
| Époques-rover servies par le plan des bases restantes | 232 501 sur 1 601 972 | 38 230 sur 755 960 | 25 183 sur 751 447 |

- **Fausses alertes.** Ces stations permanentes ne bougent pas. Pourtant la veille en écarte une pour
  « dérive » **1,6 fois par passage de 75 minutes** le 14 novembre, au seuil exact de ses réglages (2,5 cm en
  plan, 4,5 cm en hauteur). Le déplacement qu'elle estime sur des liaisons de 25 à 100 km se promène de 2 à
  4 cm en une demi-heure : troposphère réelle, orbites radiodiffusées, multitrajet, que le simulateur ne
  faisait pas varier ainsi. Une base écartée ne revient presque jamais dans l'heure (5 retours pour 237
  exclusions). Le coût est mesuré au § 3.5 (cas de STJ9) : c'est le premier réglage à revoir (§ 5).
- **Sauts de cycle.** Les récepteurs réels annoncent beaucoup de pertes de verrouillage : 43 676 sauts sur
  les bases en 144 passages le 14 novembre. La réparation à l'entier, livrée par le VBS+, en répare 97 % (85 %
  en janvier, où la veille met vingt fois plus de signaux en quarantaine pour demi-cycle).

### 3.5 D'où viennent les fausses fixations : la sonde

Une sonde a été ajoutée au banc (`--sonde-reelle FICHIER`). À chaque époque, elle compare la correction
servie aux mesures du rover, dont la position est connue : la phase reçue et la phase du rover, chacune moins
sa distance calculée, différenciées entre elles puis par rapport au satellite le plus haut, doivent retomber
sur un nombre entier de cycles. Ce qui reste est **l'erreur de la correction** (plus le multitrajet du
rover), satellite par satellite. Elle répond à la question « est-ce le rover ou la correction qui se
trompe ? ».

| Cas | Passage | Fausses fixations | Ce que dit la sonde | Verdict |
|---|---|---|---|---|
| TANZ, GPS seul, à 19,6 km | 14 nov., 00 h, `gps-nord` | VBS+ 59, VRS 63, base seule 0 (elle ne fixe que 2,5 %) | correction juste : moins de 0,07 cycle (1,3 cm) sur chaque satellite et chaque bande, pour le VRS comme pour le VBS+ | **le rover** : 5 satellites, un jeu d'entiers faux validé (erreur stable de 16 cm au nord et 32 cm en hauteur, 2 min 30) ; son niveau de protection lève l'alerte à chacune de ces époques |
| STJ9, à 10 km | 14 nov., 08 h, `gal-nord` | VBS+ 90, autres 0 | écarts de 0,2 à 0,35 cycle sur les satellites bas | **la veille** : fausse alerte « dérive » sur la base voisine (BRM2) ; le VBS+ sert alors le rover depuis la base suivante, à 34 km ; solution fixée à −10,5 cm en hauteur, sans erreur en plan |
| MAKS, 1 237 m, à 34 km | 14 nov., 22 h et 08 h, `gal-sud` | VBS+ 54 et 8, autres 0 (elles ne fixent que 5 %) | correction fausse de 0,35 cycle sur un satellite à 25° | **la correction** : rover de montagne servi par le plan des bases restantes (RIXH muette, plus de triangle) ; le terme d'altitude ne l'arrange pas (121 au lieu de 54 sur la même heure) |
| INSA, à 0,3 km d'EOST | 14 nov., 16 h, essai du § 3.1 | VBS+ 108, autres 0 | – | **le régime** : hors de tout triangle, le VBS+ sert un plan en extrapolation, qui ne passe pas par la base toute proche ; biais stable de 5 à 7 cm |

Le passage `h00-gps-nord` du 14 novembre, en détail. Ses 59 fausses fixations du VBS+ et ses 63 du VRS sont
toutes sur TANZ, en trois épisodes entre 3 159 et 3 311 s. Ni un satellite bas (les cinq satellites sont
entre 29° et 75°), ni une base : la base AUBU avait bien un satellite qui dérivait à ce moment-là (contrôle
`vp_banc phases`), mais en la retirant du réseau la fausse fixation reste identique, et le terme d'altitude
ne la retire pas non plus. Les mesures de TANZ et de sa base la plus proche retombent sur des entiers à
0,09 cycle près. La base seule n'a pas de fausse fixation dans ce passage parce qu'elle ne fixe presque
jamais ce rover. Les 26 fausses fixations « base seule, VRS, VBS » du passage voisin `h00-gps-sud` sont
d'une autre nature : des rovers à plus de 50 km de leur base, que le VBS+ refuse de servir en phase (0).

Bilan des causes, par famille :

- **deux constellations** (14 novembre) : les 212 fausses fixations du VBS+ sont, pour 152, dans les trois
  passages de STJ9 et de MAKS ci-dessus ; le reste (60, jackknife) est partagé avec les autres voies (rover
  à plus de 25 km servi par une base seule, par exemple DRUL à 48 km : 41 à 43 pour toutes les voies) ;
- **GPS seul** : fausses fixations sur toutes les voies, y compris la base seule à moins de 20 km (865 le
  14 novembre). Avec 5 à 7 satellites, le rover d'évaluation valide de mauvais entiers ; le cas de TANZ en
  est l'exemple vérifié. Ces chiffres jugent le rover d'évaluation, pas les corrections.

## 4. Pannes injectées sur données réelles

Les pannes des scénarios du banc sont injectées dans les mesures réelles par le même code que dans les
mesures simulées (§ 2.2). Passage de mesure : le 14 novembre, les six rovers à deux constellations du nord
(`gal-nord`), la panne sur la base la plus proche du premier rover (BRM2). Réglages livrés. Fenêtres de 10 h
et 22 h (deux passages, 43 200 époques-rover par voie) ; quatre fenêtres pour la référence et les dérives.

### 4.1 Tableau

Fausses fixations par voie, et époques fixées du VBS+.

| Panne injectée | Passages | Base seule | VRS | VBS | **VBS+** | VBS+ fixées | Ce que fait la veille |
|---|---:|---:|---:|---:|---:|---:|---|
| aucune (référence) | 4 | 2 | 2 | 2 | **0** | 42,5 % | 8 bases écartées à tort |
| base qui saute de 17 cm (plan et hauteur mêlés) | 2 | 517 | 536 | 5 295 | **0** | 25,3 % | base écartée à l'époque même du saut |
| base qui saute de 17 cm en hauteur | 2 | 516 | 644 | 5 134 | **0** | 25,3 % | idem |
| base qui dérive de 6 cm en plan (3 mm/min) | 4 | 7 898 | 6 466 | 6 476 | **0** | 27,6 % | base écartée entre 2,7 et 3,3 cm de dérive |
| base qui dérive de 6 cm en hauteur | 4 | 87 | 87 | 87 | **32** | 41,9 % | **jamais écartée** |
| saut d'un cycle sur un signal, sans drapeau | 2 | 2 | 2 | 2 | **0** | 40,4 % | saut marqué ou réparé |
| signal qui devient faux peu à peu | 2 | 81 | 12 | 12 | **0** | 29,3 % | signal en quarantaine ; base écartée dans un passage |
| base muette (30 s, puis 5 min) | 2 | 2 | 2 | 2 | **0** | 35,7 % | – |
| sauts de cycle semés sur toutes les bases (un par base toutes les 2 min, un demi-cycle sur six) | 2 | 0 | 0 | 0 | **75** | 32,1 % | 359 sauts semés |

### 4.2 La veille

- **Sauts et dérive en plan : la protection tient sur le réel.** Le VBS+ n'a aucune fausse fixation là où les
  autres voies en ont des centaines ou des milliers. La dérive de 3 mm par minute est vue entre 2,7 et
  3,3 cm : avant le seuil d'une fausse fixation.
- **Dérive lente en hauteur : non détectée.** Six centimètres en vingt minutes passent dans l'écart
  troposphérique du filtre de la veille. Le VBS+ y a 32 fausses fixations (87 pour les autres voies, à peine
  au-dessus du seuil de 10 cm). C'est le point faible connu (la veille de hauteur par mode commun, mesurée en
  simulation, n'avait pas été retenue), confirmé sur le réel.
- **Fausses alertes : le vrai prix de la veille sur le réel** (§ 3.4) : une base écartée à tort 1,4 à 2,1
  fois par passage. Elles coûtent des époques fixées (le VBS+ perd son triangle), et des fausses fixations
  quand le rover se retrouve servi par une base lointaine (§ 3.5, cas de STJ9). Réglages essayés : § 5.1.

### 4.3 La réparation des sauts de cycle

- **Sauts réels** : les récepteurs annoncent beaucoup de pertes de verrouillage ; 97 % sont réparées à
  l'entier le 14 novembre (42 208 sur 43 676), 85 % en janvier.
- **Sauts semés** : 359 sauts ajoutés en deux passages (dont 56 demi-cycles, 166 annoncés). Les voies sans
  veille s'effondrent sans se tromper (17 à 18 % d'époques fixées au lieu de 28 à 36 %, aucune fausse
  fixation) ; le VBS+ tient mieux (32,1 % au lieu de 40,4 %) mais a **75 fausses fixations**. Leur cause a
  été cherchée avec la sonde, qui écrit aussi la part entière de l'écart entre la correction et le rover :
  **aucun saut de cycle n'est passé dans la correction** (ni saut d'un nombre entier de cycles sans annonce,
  ni demi-cycle). Les 75 sont deux épisodes (ENTZ, 23 époques ; EOST, 52) où le VBS+, qui a perdu son
  triangle (trop peu de satellites sans saut), sert la **base la plus proche seule** (BRM2, à 15 et 19 km) :
  la solution est fixée à +10,4 et +10,5 cm en hauteur, sans erreur en plan, avec 14 satellites, soit un
  demi-centimètre au-dessus du seuil d'une fausse fixation. La voie « base seule », servie par la même base,
  ne fixe presque pas pendant ce temps et n'a donc pas de fausse fixation. C'est un biais de hauteur de la
  ligne de base seule, de même taille que celui du cas de STJ9 (§ 3.5). La réparation des sauts n'est pas en
  cause.

### 4.4 La garde de courbure (8 cm)

Elle ne s'est **jamais déclenchée utilement** : 22 époques-rover sur 1,6 million le 14 novembre, aucune les
13 et 20 janvier, y compris le jour le plus agité de l'année. L'écart des bases au plan, pour le pire
satellite, reste entre 2 et 6 cm sur ce réseau. À 16 cm, rien ne change ; à 4 cm, voir § 5.3.

### 4.5 La station témoin (5 km au plus, moyenne sur deux minutes)

Montage : EOST est la base visée par la panne, ETOI (à 1,1 km d'elle) la station témoin, ENTZ et STJ9 les
rovers servis (`--temoin-reel --temoin-par-base --temoin-portee 5 --temoin-biais-n 120`). Deux passages par
cas.

| Panne | Fausses fixations, base seule / VRS | VBS+, sans la garde du témoin | VBS+, témoin par base | VBS+, témoin de zone |
|---|---:|---:|---:|---:|
| aucune | 0 / 0 | 0 | 0 | 0 |
| saut de 17 cm (plan, hauteur) | 326 / 320 à 339 | 0 | 0 | 0 |
| dérive de 6 cm en plan | 4 006 / 4 248 | 0 | 0 | 0 |
| dérive de 6 cm en hauteur | 107 / 107 | 0 | 0 | 55 |

- **Aucune fausse alerte** de la station témoin par temps calme (aucun retrait, aucune base écartée par
  elle).
- **Elle n'a jamais eu à agir** : dans chaque cas, la veille a écarté la base fautive avant elle. Le
  résultat est le même avec ou sans sa garde. Son jugement par base est lent sur le réel : il lui faut des
  époques fixées, et le rover d'évaluation en donne peu (31 à 309 par heure sur la base visée).
- En mode « retrait de zone », la dérive verticale laisse 55 fausses fixations : ce mode n'apporte rien ici.

Verdict : sans défaut, sans gain mesurable sur ces cas. La station témoin reste une option, comme décidé.

### 4.6 Le repli (50 km)

- **Base muette** : le VBS+ sert le plan des bases restantes pendant la coupure ; aucune fausse fixation,
  35,7 % d'époques fixées au lieu de 40,4 %.
- **Au-delà de 50 km d'une base seule** : le VBS+ ne sert que le code. Sur les trois jours calmes et le jour
  agité, aucune époque fixée et aucune fausse fixation, là où la base seule fixe 1 à 18 % des époques et
  fait de 3 à 334 fausses fixations par tranche et par jour (§ 3.2, § 3.3). La limite de 50 km est confirmée
  par le réel.

## 5. Réétalonnage sur le réel

Règle de la mission : un réglage livré ne change que si le réel le justifie **sans aucune fausse fixation de
plus, passage par passage** ; sinon il est proposé, avec ses chiffres. Chaque candidat est rejoué sur les
passages réels (comparaison passage par passage, `reel/bilan.py --comparer`) et, s'il peut agir en
simulation, sur les passages du banc simulé (189 au complet).

| Réglage | Verdict |
|---|---|
| Au bord du réseau, tout près d'une base : la proximité au lieu du plan en extrapolation | **changé** (§ 5.2) |
| Seuils de la veille (2,5 cm en plan, 4,5 cm en hauteur) | **gardés** (2,0 cm en plan essayé du 29/11 au 04/12/2026 puis refusé, voir la fin du § 5.1) ; 3 cm en plan proposé, non retenu par la règle (§ 5.1) |
| Bruit de mesure du filtre de la veille (6 mm) | **gardé** (12 mm essayé du 29/11 au 04/12/2026 puis refusé, voir la fin du § 5.1) ; 12 mm proposé, seul ou avec un seuil en plan de 2,0 cm : les meilleurs compromis mesurés, non retenus par la règle (§ 5.1) |
| Garde de courbure (8 cm) | **gardée** ; 4 cm gagne sur le réel mais perd sur le banc simulé (§ 5.3) |
| Terme d'altitude de la troposphère | **reste éteint** (§ 5.4) |
| Station d'état du PPP-RTK, mode « loin » | **reste éteinte** : jamais servie sur le réel (§ 5.5) |
| Facteurs du niveau de protection | **inchangés** : le risque est tenu (§ 5.6) |

### 5.1 La veille : ses fausses alertes

Le défaut à corriger (§ 3.4, § 3.5) : sur des stations qui ne bougent pas, la veille écarte une base pour
« dérive » 1,4 à 2,1 fois par passage. Deux mesures par réglage :

- **fausses alertes**, comptées sur toute la journée en mode « veille seule » (`--surveillance-seule 1`, sans
  rover, 19 s par passage) : huit réseaux de sept bases, douze heures le 14 novembre (96 passages) et six
  heures le 20 janvier (48 passages) ;
- **détection d'une vraie dérive** injectée (6 cm en plan à 3 mm/min), avec les rovers : à quelle dérive la
  base est écartée, et les fausses fixations du VBS+ (quatre passages de six rovers).

| Réglage de la veille | Fausses alertes par passage, 14 nov. / 20 janv. | Vraie dérive vue à | VBS+ : fausses fixations sous dérive | VBS+ : époques fixées sans panne |
|---|---:|---:|---:|---:|
| **livré** : plan 2,5 cm, hauteur 4,5 cm, bruit 6 mm | 1,73 / 1,44 | 2,7 à 3,3 cm | 0 | 42,5 % |
| hauteur 8 cm seule | 1,57 / 1,44 | 2,7 à 3,3 cm | 0 | 42,6 % |
| plan 3,0 cm (hauteur 8 cm) | 0,70 / 0,56 | 3,1 à 3,9 cm | 0 | 41,7 % |
| plan 3,5 cm | 0,51 / 0,12 | 3,7 à 4,4 cm | 24 | 45,7 % |
| plan 4,0 cm | 0,12 / 0,12 | 4,1 à 5,4 cm | 112 | 45,1 % |
| troposphère du filtre plus libre | pas de baisse (4 pour 4 sur deux passages) | 2,7 à 3,3 cm | 0 | 38,7 % |
| masque d'élévation du filtre à 15° ou 20° | 1,44 (livré : 1,65 sur les mêmes 48 passages) | – | – | – |
| déplacement du filtre quatre fois plus lent | 0,83 (idem) | – | – | – |
| **bruit de mesure du filtre à 12 mm** | 0,12 (idem) | 3,0 à 4,1 cm | 0 | 45,6 % |

Ce que cela dit.

- Les fausses alertes sont presque toutes en plan ; relâcher la hauteur seule n'en retire qu'une sur dix.
- **Relâcher le seuil en plan se paie tout de suite** : à 3,5 cm la vraie dérive est vue trop tard (24
  fausses fixations), à 4 cm bien trop tard (112).
- **Le seuil à 3,0 cm** retire 60 % des fausses alertes et voit encore la dérive à temps sur le réel. Mais il
  ne passe pas la règle : sur le réel, quatre passages de rovers GPS seul ont des fausses fixations de plus
  (14 novembre : 4 → 8, 22 → 64, 23 → 36 ; 20 janvier : 0 → 10), pour trois qui en ont moins (dont 54 → 0
  sur le rover de montagne) ; avec deux constellations seules, 97 → 43 sans passage pire. Sur le banc
  simulé, cinq passages du scénario « base qui dérive » en gagnent (0 → 1, 1, 8, 14, 14 ; total 520 → 558),
  les 184 autres sont identiques ou égaux. **Non changé.**
- **Doubler le bruit de mesure supposé par le filtre** (12 mm au lieu de 6) est le meilleur compromis
  mesuré : les fausses alertes sont divisées par quatorze, la dérive reste vue entre 3,0 et 4,1 cm sans
  fausse fixation, le saut est vu à l'époque même, la dérive en hauteur ne laisse plus de fausse fixation
  (32 avec le réglage livré), et le VBS+ fixe 3 points de plus sur le passage de mesure. Le réel porte plus
  de bruit de phase que le simulateur (multitrajet, troposphère, orbites radiodiffusées) : le filtre réglé
  sur le simulateur prend ce bruit pour un déplacement. Vérification passage par passage :

  | Bruit du filtre à 12 mm contre 6 mm | Fausses fixations du VBS+ | Passages avec plus | Passages avec moins | Époques fixées |
  |---|---:|---:|---:|---:|
  | Réel, 14 novembre, 47 passages | 407 → 387 | 1 (GPS seul : 22 → 64) | 2 (dont le rover de montagne : 54 → 0) | 23,2 % → 24,8 % |
  | …dont rovers à deux constellations | 97 → 43 | 0 | 1 | 31,2 % → 33,0 % |
  | Réel, 20 janvier, 35 passages | 106 → 101 | 1 (GPS seul : 0 → 10) | 2 | 15,6 % → 15,7 % |
  | Banc simulé, 99 passages | 520 → 579 | 6, tous du scénario « base qui dérive » (0 → 1, 3, 1, 8, 20, 26) | 0 | 70,9 % → 70,9 % |
  | Banc simulé, trous, bords et sites réels, 90 passages | 578 → 578 | 0 | 0 | identiques au bit près |

  Il **ne passe pas la règle** : deux passages réels de rovers GPS seul et six passages simulés ont des
  fausses fixations de plus. Le passage réel le plus touché a été examiné à la sonde : les fausses fixations
  ajoutées sont celles d'un rover GPS seul à 6 satellites servi par le plan en extrapolation au bord du
  réseau, qu'une fausse alerte de la veille écartait par hasard dans la référence. En simulation, la dérive
  est vue un peu plus tard (c'est le prix du filtre plus lent). **Non changé ; proposé au propriétaire**,
  qui a ici un vrai arbitrage : 93 % de fausses alertes en moins et moitié moins de fausses fixations pour
  les rovers à deux constellations sur le réel, contre 59 fausses fixations de plus (sur 1,5 million
  d'époques) dans le scénario simulé de dérive et un risque accru pour les rovers GPS seul au bord du réseau.
- **Bruit du filtre à 12 mm et seuil en plan resserré à 2,0 cm** (au lieu de 2,5) : essayé après coup pour
  rendre à la détection de la dérive ce que le filtre plus lent lui retire. Vérification complète :

  | Bruit 12 mm et seuil en plan 2,0 cm, contre le réglage livré | Fausses fixations du VBS+ | Passages avec plus | Passages avec moins | Époques fixées |
  |---|---:|---:|---:|---:|
  | Réel, 14 novembre, 47 passages | 407 → 411 | 2 (GPS seul : 22 → 64 et 23 → 39) | 1 (le rover de montagne : 54 → 0) | 23,2 % → 24,6 % |
  | …dont rovers à deux constellations | 97 → 43 | 0 | 1 | 31,2 % → 32,3 % |
  | Réel, 20 janvier, 35 passages | 106 → 101 | 1 (GPS seul : 0 → 10) | 2 | 15,6 % → 15,6 % |
  | Banc simulé, 99 passages | 520 → 520 | 0 | 0 | 71,15 % → 71,15 % |
  | Banc simulé, trous, bords et sites réels, 90 passages | 578 → 578 | 0 | 0 | identiques |

  Fausses alertes sur le réel : 0,33 par passage au lieu de 1,65 sur les mêmes 48 passages du 14 novembre
  (cinq fois moins ; ~~celles qui restent sont toutes en hauteur~~ — **corrigé le 03/12/2026** : sur les 16 qui
  restent, 11 sont en plan et 5 en hauteur ; l'outil de l'époque classait avec l'ancien seuil). Pannes injectées sur le réel (quatre
  passages par panne, six rovers) : aucune fausse fixation du VBS+ sous le saut en plan, le saut en hauteur,
  la dérive en plan, la dérive en hauteur et le signal faux ; la dérive en plan est vue entre 2,5 et 3,6 cm
  (livré : 2,7 à 3,3 cm), le saut à l'époque même. En simulation, la dérive est vue plus tôt qu'avec le
  réglage livré (1,9 cm au lieu de 2,5 cm sur le premier passage) : les six passages simulés que le bruit à
  12 mm seul dégradait ne le sont plus.

  C'est le meilleur réglage à seuils fixes mesuré, mais il **ne passe pas la règle** non plus : trois passages
  réels de rovers GPS seul ont des fausses fixations de plus (les mêmes que plus haut, pour la même raison :
  une fausse alerte de la veille écartait par hasard, dans la référence, la base qui les servait mal).
  **Non changé ; rangé comme proposition.** La mission suivante (« VBS+ réel, partie 2 », sujet D) reprend
  le problème autrement : une veille dont le seuil suit le bruit mesuré de chaque base, au lieu de seuils
  fixes réglés à la main.

#### Décision du propriétaire du 29/11/2026, remesure du 03/12/2026, décision du 04/12/2026

**Décision du 04/12/2026, après la remesure ci-dessous : le réglage à 12 mm et 2,0 cm est refusé. Le réglage
livré reste 6 mm et 2,5 cm.** Ce qui suit est gardé comme mesure.

Le 29/11/2026, le propriétaire avait retenu le réglage : bruit de mesure du filtre à 12 mm, seuil en plan à 2,0 cm. La règle
d'acceptation devient : aucune fausse fixation de plus, passage par passage, pour les rovers à deux
constellations ou plus, et moins de fausses fixations au total ; les rovers GPS seul deviennent un cas toléré
(écrit dans « Limites connues » du README de `c_port/vbs-plus`).

Les chiffres ci-dessus ont été remesurés avec ce réglage, sur les mêmes jeux, sur le dépôt de
référence, et cette fois avec **les deux rovers d'évaluation** (le second n'existait pas lors de la mesure
d'origine). Le détail est dans `docs/reel/resultats-3.md`, § 3. « Ancienne » : 6 mm et 2,5 cm ; « nouvelle » :
12 mm et 2,0 cm.

| Mesure | Ancienne veille | Nouvelle veille |
|---|---:|---:|
| Fausses alertes par passage d'une heure, 14 novembre, 96 passages | 1,73 | 0,56 |
| Fausses alertes par passage d'une heure, 20 janvier, 48 passages | 1,44 | 0,75 |
| Les 48 passages du tableau ci-dessus (14 novembre, six heures) | 1,65 | 0,33 |
| Bases écartées sur 24 heures, huit réseaux, 14 novembre | 99 | 70 |
| Temps hors service des bases sur ces 24 heures | 38 % | 30 % |
| Dérive en plan vue à | 2,7 à 3,3 cm | 2,5 à 3,6 cm |
| Saut en plan ou en hauteur | à la seconde | à la seconde |
| Banc simulé, 99 passages, secondes de fausse fixation du VBS+ | 520 | 520, aucun passage n'empire |
| Banc simulé, trous, bords et sites, 90 passages | 578 | 578, aucun passage n'empire |

Passages réels sans panne, voie VBS+, secondes de fausse fixation (82 passages) :

| Rovers | Premier rover | Passages qui empirent | Second rover | Passages qui empirent |
|---|---:|---|---:|---|
| Deux constellations (65 passages) | 101 → 43 | aucun | 198 → 205 | **2** : 0 → 15 et 187 → 190 |
| GPS seul (17 passages), cas toléré | 412 → 469 | 3 : 22 → 64, 23 → 39, 0 → 10 | 262 → 1 118 | 3 : 0 → 848, 13 → 15, 126 → 132 |

- Le premier rover retrouve les chiffres d'origine, au passage près.
- **Le second rover ne tient pas la règle** : deux passages à deux constellations empirent, de peu, et son total
  à deux constellations monte de 7 secondes. Les deux rovers ne s'accordent pas.
- Le « cinq fois moins » de fausses alertes ne vaut que pour les 48 passages du tableau : sur toute la journée du
  14 novembre c'est 3,1 fois moins, le 20 janvier 1,9 fois moins, et sur 24 heures d'affilée 29 % de moins.
- Sur deux réseaux jamais vus (Nord et Île-de-France, cinq jours), le gain est plus petit encore et la règle n'est
  pas tenue à la lettre non plus (`docs/reel/resultats-3.md`, § 5 et § 6).

### 5.2 Au bord du réseau, tout près d'une base : changé

Trouvé en mesurant le plafond du rover (§ 3.1, § 3.5). Un rover hors de tout triangle était servi par le plan
des bases en extrapolation, même à 300 m d'une base. Ce plan est un ajustement sur plusieurs bases : il ne
passe pas par la base voisine, et laissait un biais de 5 à 7 cm.

Nouvelle règle, livrée (`bord_proche_km`, 5 km, la même distance que la proximité de secours) : **hors de
tout triangle et à moins de 5 km d'une base qui parle, la proximité** (cette base portée au point du rover)
**au lieu du plan**. `--bord-proche 0` rend l'ancien comportement.

| Mesure | Avant | Après |
|---|---:|---:|
| INSA, à 0,3 km d'EOST, six heures : fausses fixations du VBS+ | 108 | **0** |
| …époques fixées | 56,6 % | 68,3 % |
| MULH, à 4,3 km de RIXH : époques fixées (aucune fausse fixation avant comme après) | 60,4 % | 67,8 % |
| ETOI, à 1,1 km d'EOST, dans un triangle | 65,3 % | 65,3 % |
| 83 passages réels de la campagne (14 novembre et 20 janvier) | 513 | 513 ; aucun passage avec plus ni avec moins |
| 36 passages simulés où la règle peut agir (bords du banc et bords des sites réels) | – | identiques au bit près |

Essai : `au_bord_du_reseau_tout_pres_d_une_base_la_proximite_remplace_le_plan` (`tests/t_banc.c`).

### 5.3 La garde de courbure : 8 cm gardé

| Seuil | 20 janvier (agité), 35 passages | 14 novembre, 24 passages |
|---|---|---|
| 16 cm | identique à 8 cm | – |
| **8 cm (livré)** | 106 fausses fixations, 15,6 % d'époques fixées | 307, 22,6 % |
| 4 cm | 80 (un passage : 73 → 47 ; aucun pire), 14,9 % ; 138 époques-rover en mode dégradé | 210 (un passage : 184 → 87 ; aucun pire), 22,2 % ; 44 époques en mode dégradé |

À 8 cm la garde ne se déclenche pas sur ce réseau ; à 4 cm elle agit un peu et retire des fausses fixations
dans des passages de rovers GPS seul, sans en ajouter, pour un demi-point d'époques fixées (14 novembre,
quatre fenêtres, 47 passages : 407 → 234, trois passages avec moins, aucun avec plus).

Mais sur le banc simulé (189 passages), 4 cm ne passe pas la règle :

| Banc simulé | Fausses fixations, 8 cm → 4 cm | Passages avec plus | Époques fixées |
|---|---:|---:|---:|
| 99 passages du banc | 520 → 525 | 1 | 70,9 % → 68,6 % |
| 36 passages de trous et de bords | 206 → 387 | 4 | 26,2 % → 22,1 % |
| 54 passages de sites réels simulés | 372 → 479 | 9 | 60,4 % → 57,4 % |

En simulation, passer en mode dégradé plus tôt renvoie le rover sur une base seule lointaine, qui se trompe
plus que la station virtuelle. **Le seuil de 8 cm est gardé.**

### 5.4 Le terme d'altitude de la troposphère : reste éteint

Le réseau a du relief (185 à 1 237 m). Avec `--altitude`, passage par passage :

- 14 novembre, 47 passages : 407 → 396 fausses fixations au total, mais deux passages en ont plus, dont le
  rover de montagne MAKS (54 → 121 et 0 → 4), pour trois qui en ont moins ;
- 20 janvier, 35 passages : 106 → 110, un passage avec plus (73 → 77), aucun avec moins.

La sonde le confirme sur MAKS : l'erreur de la correction ne baisse pas (30 à 50° d'élévation : 14 mm en
médiane sans le terme, 20 mm avec). Non retenu ; il reste une option.

### 5.5 La station d'état du PPP-RTK, mode « loin » : reste éteinte

Rejouée sur les passages qui ont des rovers à plus de 50 km d'une base (16 passages le 14 novembre, 12 le
20 janvier). L'état du réseau est estimé à chaque époque, mais **la station d'état n'est jamais servie** :
elle est refusée à toutes les époques-rover pour « moins de sept satellites sûrs » (ses propres gardes
d'incertitude). Les résultats sont identiques au bit près à ceux de la référence. Ni gain ni risque sur ce
réseau réel de sept bases : elle reste éteinte, et le gain mesuré en simulation (mode « loin ») n'est pas
confirmé par le réel.

### 5.6 Les facteurs du niveau de protection : inchangés

Niveau de protection du rover (#311), réglages livrés (risque de 10⁻³ par époque, limites d'alerte de 10 cm
en plan et 20 cm en hauteur), calculé sur la voie VBS+ :

| | 14 novembre, deux constellations (40 passages) | 20 janvier, jour agité (36 passages) |
|---|---:|---:|
| Époques-rover | 208 797 | 298 758 |
| …fixées | 66 252 | 46 513 |
| …où le rayon est utilisable (pas d'alerte) | 57 938 (87 % des fixées) | 16 927 (36 %) |
| Erreur vraie au-delà du rayon, **sans alerte** | **0** | **0** |
| Erreur au-delà de la limite d'alerte sans alerte (époques trompeuses) | 0 | 0 |
| Pire rapport erreur / rayon, époques sans alerte | 0,86 | 0,65 |
| Rayon en plan (médiane des passages) | 8,0 cm | – |

Le risque annoncé est tenu sur le réel : aucun dépassement sans alerte sur 74 865 époques utilisables (à
10⁻³, on en attendrait jusqu'à 75). Le pire rapport erreur / rayon est de 0,86 : la marge existe mais elle
est mince, ce n'est pas le moment de réduire les facteurs. Toutes les fausses fixations examinées à la sonde
(§ 3.5) étaient sous alerte. Le jour agité, le rayon n'est utilisable qu'à une époque fixée sur trois (les
rovers GPS seul y dominent).

## 6. Bilan : simulé et réel côte à côte

### 6.1 Époques fixées par temps calme, par tranche

Simulé : scénario « calme » du banc (#302, réglages livrés). Réel : 14 novembre, rovers à deux
constellations (tour à tour et jackknife réunis) ; à moins de 5 km, les deux lignes de base du § 3.1.

| Tranche | Simulé : base seule | Simulé : VRS | Simulé : VBS+ | Réel : base seule | Réel : VRS | Réel : VBS+ |
|---|---:|---:|---:|---:|---:|---:|
| 0–5 km | 78,6 % | 82,5 % | 82,5 % | 64 à 77 % | 73 à 77 % | 65 à 68 % |
| 10–15 km | 79,5 % | 87,3 % | 87,2 % | 21,6 % | 58,2 % | 57,0 % |
| 15–20 km | 76,8 % | 85,0 % | 85,0 % | 34,6 % | 39,9 % | 48,1 % |
| 20–30 km | 74,2 % | 83,9 % | 83,9 % | 20,6 % | 32,7 % | 34,3 % |
| 30–40 km | 70,1 % | 91,9 % | 91,9 % | 3,5 % | 3,5 % | 9,1 % |
| 40–50 km | 70,1 % | 86,7 % | 86,6 % | 10,3 % | 10,3 % | 8,8 % |
| 50–75 km | 56,8 % | 82,6 % | 82,6 % | 3,8 % | 3,8 % | 0 % (code seul) |

Écart-type des époques fixées du VBS+ : 11 à 12 mm en plan et 17 à 20 mm en hauteur en simulation ; 8 à
13 mm et 21 à 31 mm sur le réel jusqu'à 30 km.

### 6.2 Fausses fixations et pannes

| | Simulé (banc, 99 passages, 1,5 million d'époques par voie) | Réel |
|---|---|---|
| Temps calme, deux constellations | base seule, VRS, VBS, VBS+ : 0 partout (une tranche de la base seule : 163) | 14 novembre, 633 600 époques : base seule 88, VRS 78, VBS 78, **VBS+ 212** |
| Base qui saute | VBS+ 0 | VBS+ 0 ; base seule 517, VRS 536, VBS 5 295 |
| Base qui dérive en plan | VBS+ 0 | VBS+ 0 ; base seule 7 898, VRS 6 466 |
| Base qui dérive en hauteur | (pas dans le banc) | VBS+ 32 ; autres 87 ; non détectée |
| Signal faux | VBS+ 218 (cause non établie) | VBS+ 0 ; base seule 81, VRS 12 |
| Base muette | VBS+ 1 | VBS+ 0 |
| Fausses alertes de la veille sans panne | aucune | 1,4 à 2,1 par passage |
| Garde de courbure (8 cm) | se déclenche par atmosphère agitée | ne se déclenche pas, même le jour le plus agité |
| Station d'état du PPP-RTK, mode « loin » | gain net au-delà de 50 km | jamais servie |
| Niveau de protection | risque tenu avec le VBS+ | risque tenu |

### 6.3 Les écarts entre simulé et réel, expliqués

1. **Le rover d'évaluation plafonne plus bas sur le réel** (§ 3.1) : 64 à 77 % à moins de 2 km d'une base,
   contre 79 % en simulation. Il revalide ses entiers à chaque époque et les perd sur du multitrajet réel
   que le modèle du simulateur ne rend pas. Tous les taux réels sont à lire sous ce plafond, et aucun ne dit
   ce que fixerait un UM980.
2. **La correction réelle est moins juste que la correction simulée, et l'écart grandit avec la distance.**
   Mesuré par la sonde (une heure du 14 novembre, satellites au-dessus de 30°, médiane / 95 %) :

   | Distance à la base | Base seule | Station virtuelle dans un triangle |
   |---|---:|---:|
   | 10 km | 6 / 21 mm | 5 / 16 mm |
   | 15 à 19 km | 9 à 10 / 28 à 39 mm | 7 / 24 mm |
   | 25 km | 11 / 50 mm | 7 / 23 mm |
   | 42 à 48 km | 20 à 31 / 78 à 100 mm | pas de triangle |

   Le simulateur donnait des erreurs d'interpolation de quelques millimètres jusqu'à 50 km. Sur le réel, 2 à
   4 cm à 95 % dès 15 km suffisent à faire perdre la fixation au rover d'évaluation ; au-delà de 30 km, plus
   rien ne fixe. Ce que le réel ajoute : troposphère locale (relief de 185 à 1 237 m), orbites
   radiodiffusées, multitrajet des stations, récepteurs de cinq marques.
3. **Le réseau réel n'est pas un hexagone.** Bases inégalement espacées (25 à 66 km), une base muette une
   partie du jour (RIXH), beaucoup de rovers au bord ou hors de tout triangle. Les régimes de secours du
   VBS+ (plan des bases restantes, bord) servent 14 % des époques le 14 novembre ; c'est là que se trouvent
   ses fausses fixations propres (§ 3.5).
4. **La veille a des fausses alertes sur le réel, aucune en simulation** (§ 3.4, § 5.1). Son filtre, réglé
   sur le bruit du simulateur, prend le bruit réel pour un déplacement de base. C'est l'écart qui coûte le
   plus au VBS+ : avec un filtre qui n'en fait presque plus (§ 5.1), il fixe 3 points de plus sur le passage de
   mesure, et il a moins de fausses fixations chez les rovers à deux constellations.
5. **Des rovers que le banc n'avait pas : GPS seul.** Avec 5 à 7 satellites, le rover d'évaluation valide de
   mauvais entiers quelle que soit la voie (§ 3.5). Le banc simulé n'avait que des rovers à deux
   constellations.
6. **Les récepteurs réels annoncent des sauts de cycle par dizaines de milliers** ; le simulateur n'en
   faisait que sur demande. La réparation à l'entier en répare 85 à 97 %.
7. **L'ionosphère réelle de ce réseau reste plane.** Le jour le plus agité de 2026 divise les époques fixées
   par deux, mais l'écart des bases au plan ne dépasse pas 6 cm : la garde de courbure, utile dans le
   scénario « agité » du simulateur, ne sert pas ici.
8. **Les fichiers ne sont pas un flux.** RINEX 2.11 sans Galileo pour la plupart des stations en janvier,
   phase L2 d'un récepteur décalée d'un quart de cycle : le simulateur ne connaît pas ces accidents.

### 6.4 Ce que le réel change au jugement du VBS+

- **Confirmé** : la protection contre une base qui saute ou qui dérive en plan (0 fausse fixation, contre
  des centaines à des milliers pour les autres voies) ; la limite de 50 km (aucune fausse fixation au-delà) ;
  la réparation des sauts de cycle ; le niveau de protection ; la sortie RTCM, relue sans défaut sur tous
  les passages.
- **Confirmé en partie** : le gain d'époques fixées sur la base seule (net jusqu'à 30 km) ; sur le VRS, le
  VBS+ gagne 8 points à 15–20 km et fait jeu égal ailleurs.
- **Pas confirmé** : « moins de fausses fixations que le VRS par temps calme ». Sur le réel, avec deux
  constellations, le VBS+ en a plus (212 contre 78 le 14 novembre, 539 contre 251 le 18), à cause des
  fausses alertes de la veille et des régimes de secours au bord.
- **Pas confirmé** : le gain de la station d'état du PPP-RTK au-delà de 50 km ; l'utilité de la garde de
  courbure et du terme d'altitude sur ce réseau.
- **Corrigé grâce au réel** : au bord du réseau, tout près d'une base, la proximité au lieu du plan en
  extrapolation (§ 5.2).

### 6.5 Ce qui n'est pas fait, et les limites

- **Un seul réseau** (Alsace, Vosges, Lorraine), quatre jours. Pas de réseau côtier, pas de plaine.
- **Jour agité en GPS seul** pour la plupart des stations (RINEX 2.11) : l'effet de l'ionosphère agitée sur
  des rovers à deux constellations n'est pas mesuré.
- **GLONASS et BeiDou non rejoués** (le banc ne les a jamais simulés).
- **Le rover d'évaluation n'est pas un récepteur du commerce** : rien ici ne dit ce qu'un UM980 fixerait.
  Aucun récepteur n'a été commandé ; tout est un rejeu de fichiers.
- **Biais de hauteur d'une dizaine de centimètres** quand le VBS+ se replie sur une base seule, à 15–34 km
  (§ 3.5, § 4.3) : mesuré, pas expliqué ni corrigé (troposphère de la ligne de base seule ?).
- **Dérive lente en hauteur d'une base** : toujours non détectée.
- **Licences** : mentions à vérifier (§ 1.1) ; `igs.gnsswhu.cn` n'a pas répondu et n'a pas servi.
- Les marées terrestres et la surcharge océanique ne sont pas corrigées (quelques millimètres en relatif).
