# VBS+ : résultats du banc

Ce document reçoit, étape par étape, les mesures du banc `c_port/vbs-plus/banc/`. Règle de la
mission : une étape n'est gardée que si le banc montre un gain **sans hausse des fausses
fixations** ; une idée qui ne gagne rien est notée « mesurée, non retenue », avec ses chiffres.

| Étape | État |
|---|---|
| 1. Ligne de référence (base seule, VRS actuel, VBS actuel) | **mesurée le 21/11/2026**, ci-dessous |
| 2. Intégrité par signal, moteur en double différence, contrôle avant émission | **partie 1 mesurée le 21/11/2026** (§ 2.1 à 2.10) : veille des bases, essai des liaisons et différence temporelle ; **partie 2 mesurée le 21/11/2026** (§ 2.11, 2.12) : hauteur seule, garde de courbure (retenue), garde du témoin ; reste à faire au § 2.10 |
| 3. Deux régimes, continuité | **partie 1 mesurée le 21/11/2026** (§ 4) : continuité de phase quand l'ancre change, repli sans saut quand l'ancre se tait ou est écartée ; **partie 2 mesurée le 21/11/2026** (§ 5) : régimes courte et moyenne distance, proximité en secours, station témoin par base ; stations témoins chiffrées sur les réseaux réels (§ 3.4 bis) ; **partie 3 mesurée le 21/11/2026** (§ 6) : troisième régime (droit de ne pas servir au-delà de 50 km), trous et bord du réseau, sites réels rejoués ; **partie 4 mesurée le 21/11/2026** (§ 7) : septième piste (défaut du plan des bases sur relief corrigé, terme d'altitude prêt, krigeage et surface régionale non retenus) |
| Pistes du 22/11 | **mesurées le 22/11/2026** (§ 9) : réparation des sauts de cycle des bases (retenue : `saut-signal` 99 → 0 fausses fixations) ; veille de hauteur par le mode commun (mesurée, non retenue : fausses alertes par temps humide) ; suppression des trous du flux (non retenue) |
| **Bilan final** | **§ 10** (22/11/2026) : réglages livrés, tableau par tranche de distance, ce qui est retenu, mesuré non retenu, pas fait |
| 4. Sortie | **mesurée le 22/11/2026** (§ 8) : trames RTCM cohérentes (1005, 1006, 1033, 1008, MSM7), époques sur la grille sans répétition ni retour, journal des métriques et fichier d'état du contrat 22 avec les champs ajoutés ; le rover du banc ne reçoit plus que les trames |

Tout est **simulé**. Aucune donnée réelle utilisable n'est dans le dépôt
(`docs/vbs-plus/inventaire.md`) ; le rejeu des données réelles se fera par le protocole de fin de
mission.

## 1. Ligne de référence (étape 1)

### 1.1 En bref

- **Atmosphère seule, sous 20 km** : aucune fausse fixation avec le VRS et le VBS actuels ;
  80 à 87 % d'époques fixées, 11 à 13 mm en plan (RMS), 18 à 21 mm en hauteur.
- **Atmosphère seule, de 20 à 50 km** : le VRS et le VBS actuels font **26 à 139 fausses fixations
  pour 10 000 époques fixées**, pour 59 à 74 % d'époques fixées. C'est la cible « moyenne
  distance » de la mission.
- **Le VBS actuel fait ce que fait le VRS** (aux chiffres près) : avec des tuiles de 10 km, le
  contrôle de pente donne presque toujours au rover sa propre station. Déjà établi par #267.
- **Une base qui bouge n'est pas vue à la cadence de ce banc (1 Hz)** : l'antenne de la base
  centrale qui saute de 17 cm, ou qui dérive de 3 mm par minute, n'est mise de côté par la
  surveillance actuelle dans aucune des 18 scènes. Résultat : **la moitié des époques fixées sont
  fausses** (4 800 à 7 100 pour 10 000), dans les trois voies. **Ce constat n'est pas général**
  (correction du 21/11 après le retour de C-4, mesures au § 2.3) : à 30 s, la même surveillance
  voit le même saut en 150 s dans 26 cas sur 30, de 3 à 6 liaisons ; c'est à 1 Hz qu'elle ne le
  confirme presque jamais (4 sur 30). La dérive lente, elle, n'est jamais vue par conception.
- **Un saut d'un cycle sur un seul signal d'une base, sans drapeau**, passe dans la station
  virtuelle : 99 fausses fixations là où le scénario calme en a 0.
- **Un fort multitrajet sur une base** fait tomber le taux de fix de 86 à 59 % et donne 39 à 43
  fausses pour 10 000.
- **Un saut d'horloge de satellite** (3 m, vu par tous les récepteurs) ne change rien, au chiffre
  près : il s'annule entre stations. Scénario gardé comme témoin.
- **Sigma annoncé par le rover** : environ 1 % des époques fixées sont à plus de 3 sigma de la
  vérité par temps calme, 6 % par atmosphère agitée ; le sigma du rover du banc est optimiste. Le critère « 3 sigma »
  est donc suivi à part, et la fausse fixation est comptée sur les seuils en centimètres.

### 1.2 Protocole

**Réseau.** Sept bases : une au centre, six autour, en triangles équilatéraux. Trois réseaux, de
côté 30, 60 et 95 km (la liaison la plus longue admise par le cœur réseau est de 100 km). Terrain
plat (150 m). Les rovers sont immobiles, sur la bissectrice d'un triangle, à une distance choisie
de la base centrale, qui est leur base la plus proche :

| Côté du réseau | Distances des rovers à la base la plus proche | Tranches |
|---|---|---|
| 30 km | 2,5 ; 7,5 ; 12,5 ; 17 km | 0–5, 5–10, 10–15, 15–20 |
| 60 km | 2,5 ; 7,5 ; 17,5 ; 25 ; 34 km | 0–5, 5–10, 15–20, 20–30, 30–40 |
| 95 km | 25 ; 35 ; 45 ; 53 km | 20–30, 30–40, 40–50, > 50 |

Une tranche mêle donc des réseaux de densités différentes (par exemple 20–30 km : un rover au
milieu d'un réseau de 60 km et un autre dans un réseau de 95 km).

**Simulation** (`ge_simnet`, vérité exacte) : 1 Hz, 15 minutes de réseau seul puis **une heure
notée**, graines 1, 2 et 3. GPS et Galileo. Bruit de code 0,3 m, de phase 2 mm.

**Réalisme commun à tous les scénarios.** Le simulateur seul est trop facile (bruit blanc, trois
fréquences partout : 98 % de fix jusqu'à 34 km d'une base seule, mesuré). Le banc ajoute donc :
le rover n'a que **deux fréquences** (GPS L1 + L2, Galileo E1 + E5b) ; chaque récepteur a un
**multitrajet de site** (sinusoïdes lentes de 2 à 10 minutes par signal, 0,8 m en code et 12 mm
en phase à l'horizon, décroissant en cos² de l'élévation), entier sur le rover, à 30 % sur les
bases. Avec cela le banc retrouve l'ordre de grandeur des bancs précédents (11 à 13 mm en plan).

**Scénarios.** Chacun dérange la base centrale (celle qui sert d'ancre aux rovers), sauf mention.
Les instants sont comptés depuis le début de l'heure notée.

| Scénario | Ce qui est dérangé |
|---|---|
| `calme` | rien ; gradient ionosphérique de 0,5 et −1 TECU par 100 km |
| `agitee` | gradient de 3,5 et −2 TECU par 100 km, onde de 0,6 TECU (150 km, 15 min) |
| `gradient` | gradient de 4 et −3 TECU par 100 km, bosse de 4 TECU (rayon 40 km) qui traverse le réseau à 120 km/h |
| `base-saute` | l'antenne saute de 17 cm (10 est, 8 nord, 12 haut) à 1 200 s |
| `derive` | l'antenne dérive vers l'est de 3 mm/min de 600 à 1 800 s (6 cm), puis reste |
| `horloge-sat` | le satellite GPS le plus haut saute de 3 m à 1 000 s, pour tous les récepteurs |
| `multitrajet` | multitrajet de plus sur la base (1,2 m en code, 18 mm en phase à l'horizon) |
| `bas` | multitrajet de plus sur les satellites sous 25°, sur tous les récepteurs |
| `coupure` | la base se tait 30 s à 900 s, puis 5 minutes à 2 000 s |
| `saut-signal` | saut d'un cycle sur une seule bande d'un satellite haut (GPS L2 ou Galileo E5a), sans drapeau, à 700, 1 500, 2 300 et 3 100 s |

**Voies** (ce que reçoit le rover) :

| Voie | Contenu |
|---|---|
| `base` | la base la plus proche qui n'est pas mise de côté par la surveillance (`ge_bases`), seule |
| `vrs` | le VRS actuel (`gv_servir`) à la position exacte du rover ; zone refusée si une base du triangle est mise de côté ; flux fermé après 3 s sans époque valide (#258), repli sur la base la plus proche, nouvel essai toutes les 10 s (cadence **supposée** du caster) |
| `vbs` | le VBS actuel (`gv_service_tuiles`) : tuiles de 10 km, contrôle de pente à 2 cm, hauteur du sol, garde des bases ; sans station témoin |

**Rover d'évaluation** : la ligne de base du dépôt (`ge_baseline`), cinématique (marche aléatoire
de 1 500 m²/s, comme le post-traitement du dépôt), arcs d'au moins 10 s. Il lit les mesures
fabriquées avant leur mise en trames RTCM. Il **repart à froid toutes les 10 minutes** (six
départs par heure) et à chaque changement de station de référence.

**Mesures**, par tranche de distance à la base la plus proche :

- *Fixées* : part des époques notées où le rover est fixé (une époque sans correction compte
  comme non fixée) ;
- *Fausses* : époques fixées à plus de **5 cm en plan ou 10 cm en hauteur** de la vérité (seuils
  de la station témoin et des bancs précédents) ; *Fausses / 10 000* : pour 10 000 époques fixées ;
- *Hors 3σ* : époques fixées dont une composante de l'erreur dépasse trois fois l'écart-type
  annoncé par le rover ;
- *1re fixation* : médiane sur les départs à froid (un départ sans fixation compte comme plus de
  600 s) ;
- *RMS* et *95 %* : sur les époques fixées, fausses comprises ;
- *Bascules* : changements de station de référence subis par le rover ;
- *Sans correction (coupures)* : époques sans rien reçu, et nombre de coupures.

La mission demande « fix à plus de 3σ de la vérité, ou plus de 5 cm ». Les deux sont mesurés,
mais séparément : le sigma annoncé par le rover du banc est optimiste (voir 1.1), et le mêler aux
centimètres noierait les vraies fausses fixations.

### 1.3 Atmosphère seule (`calme`, `agitee`, `gradient`), par tranche de distance

27 passages (3 scénarios × 3 réseaux × 3 graines). C'est le tableau à battre aux étapes 2 et 3.

| Tranche | Voie | Époques | Fixées | Fausses | Fausses / 10 000 | Hors 3σ | 1re fixation | Départs sans fixation | RMS plan / hauteur (mm) | 95 % plan / hauteur (mm) | Bascules | Sans correction (coupures) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0–5 km | base | 64800 | 78.1 % | 0 | 0.0 | 632 | 14 s | 0 sur 108 | 10.7 / 18.7 | 19 / 42 | 0 | 0 (0) |
| 0–5 km | vrs | 64800 | 82.4 % | 0 | 0.0 | 22 | 16 s | 0 sur 108 | 11.4 / 18.5 | 21 / 39 | 0 | 0 (0) |
| 0–5 km | vbs | 64800 | 82.2 % | 0 | 0.0 | 207 | 15 s | 0 sur 108 | 11.4 / 19.7 | 21 / 42 | 10 | 0 (0) |
| 5–10 km | base | 64800 | 76.4 % | 0 | 0.0 | 174 | 11 s | 0 sur 108 | 12.1 / 21.0 | 22 / 42 | 0 | 0 (0) |
| 5–10 km | vrs | 64800 | 86.2 % | 0 | 0.0 | 38 | 19 s | 0 sur 108 | 11.5 / 18.0 | 21 / 34 | 0 | 0 (0) |
| 5–10 km | vbs | 64800 | 86.2 % | 0 | 0.0 | 38 | 19 s | 0 sur 108 | 11.5 / 18.0 | 21 / 34 | 0 | 0 (0) |
| 10–15 km | base | 32400 | 58.4 % | 4 | 2.1 | 358 | 12 s | 6 sur 54 | 13.7 / 24.2 | 24 / 49 | 0 | 0 (0) |
| 10–15 km | vrs | 32400 | 86.6 % | 0 | 0.0 | 1020 | 16 s | 0 sur 54 | 12.5 / 19.9 | 22 / 39 | 0 | 0 (0) |
| 10–15 km | vbs | 32400 | 86.6 % | 0 | 0.0 | 1020 | 16 s | 0 sur 54 | 12.5 / 19.9 | 22 / 39 | 0 | 0 (0) |
| 15–20 km | base | 64800 | 49.1 % | 0 | 0.0 | 169 | 12 s | 28 sur 108 | 13.1 / 25.5 | 23 / 53 | 0 | 0 (0) |
| 15–20 km | vrs | 64800 | 80.2 % | 0 | 0.0 | 1241 | 18 s | 0 sur 108 | 12.4 / 20.8 | 22 / 42 | 0 | 0 (0) |
| 15–20 km | vbs | 64800 | 80.2 % | 0 | 0.0 | 1241 | 18 s | 0 sur 108 | 12.4 / 20.8 | 22 / 42 | 0 | 0 (0) |
| 20–30 km | base | 64800 | 39.2 % | 320 | 126.1 | 584 | 13 s | 33 sur 108 | 13.0 / 30.7 | 22 / 60 | 0 | 0 (0) |
| 20–30 km | vrs | 64800 | 66.9 % | 111 | 25.6 | 1335 | 21 s | 6 sur 108 | 13.5 / 21.3 | 25 / 44 | 0 | 0 (0) |
| 20–30 km | vbs | 64800 | 66.9 % | 111 | 25.6 | 1335 | 21 s | 6 sur 108 | 13.5 / 21.4 | 25 / 44 | 3 | 0 (0) |
| 30–40 km | base | 64800 | 31.0 % | 9 | 4.5 | 9 | 27 s | 42 sur 108 | 14.8 / 23.2 | 24 / 45 | 0 | 0 (0) |
| 30–40 km | vrs | 64800 | 74.0 % | 177 | 36.9 | 903 | 23 s | 8 sur 108 | 12.9 / 19.3 | 23 / 38 | 0 | 0 (0) |
| 30–40 km | vbs | 64800 | 73.7 % | 177 | 37.1 | 901 | 23 s | 8 sur 108 | 12.9 / 19.4 | 23 / 38 | 4 | 0 (0) |
| 40–50 km | base | 32400 | 28.4 % | 2 | 2.2 | 0 | 416 s | 21 sur 54 | 14.1 / 28.8 | 25 / 60 | 0 | 0 (0) |
| 40–50 km | vrs | 32400 | 59.2 % | 266 | 138.8 | 1208 | 128 s | 6 sur 54 | 15.0 / 23.0 | 24 / 44 | 0 | 0 (0) |
| 40–50 km | vbs | 32400 | 59.2 % | 266 | 138.8 | 1208 | 128 s | 6 sur 54 | 15.0 / 23.0 | 24 / 44 | 0 | 0 (0) |
| > 50 km | base | 32400 | 21.4 % | 0 | 0.0 | 0 | > 600 s | 28 sur 54 | 13.4 / 29.2 | 23 / 60 | 0 | 0 (0) |
| > 50 km | vrs | 32400 | 55.3 % | 125 | 69.7 | 723 | 33 s | 4 sur 54 | 14.1 / 25.3 | 25 / 51 | 0 | 0 (0) |
| > 50 km | vbs | 32400 | 55.3 % | 125 | 69.7 | 723 | 33 s | 4 sur 54 | 14.1 / 25.3 | 25 / 51 | 0 | 0 (0) |

Lecture :

- **Courte distance (< 15 km)** : zéro fausse fixation pour le VRS et le VBS ; ils fixent plus
  que la base seule (82 à 87 % contre 58 à 78 %). La précision est celle du rover, pas celle de la
  correction : 11 à 14 mm en plan dans les trois voies. La cible « sous le centimètre » de la
  mission n'est pas atteinte par la ligne de référence, et elle est bornée ici par le multitrajet
  du rover lui-même.
- **15–20 km** : encore zéro fausse fixation ; la base seule tombe à 49 %.
- **20–50 km** : les fausses fixations apparaissent (26, 37, puis 139 pour 10 000), presque toutes
  dans le scénario `agitee` (675 sur 679). La première fixation s'allonge (128 s à 40–50 km).
- **> 50 km** : 55 % fixé, 70 fausses pour 10 000.
- **Hors 3σ** : 700 à 1 300 époques par tranche dès 10 km pour le VRS, contre quelques dizaines
  sous 10 km : le sigma du rover ne suit pas l'erreur de la station virtuelle. Le VBS+ devra
  transmettre la variance d'interpolation (inventaire, § 2.6).

### 1.4 Par scénario, toutes distances

90 passages. Chaque ligne additionne les trois réseaux, les trois graines et toutes les tranches.

| Scénario | Voie | Époques | Fixées | Fausses | Fausses / 10 000 | Hors 3σ | 1re fixation | Départs sans fixation | RMS plan / hauteur (mm) | 95 % plan / hauteur (mm) | Bascules | Sans correction (coupures) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| calme | base | 140400 | 74.5 % | 163 | 15.6 | 855 | 10 s | 0 sur 234 | 12.8 / 24.3 | 23 / 50 | 0 | 0 (0) |
| calme | vrs | 140400 | 85.9 % | 0 | 0.0 | 951 | 16 s | 0 sur 234 | 11.3 / 18.8 | 20 / 38 | 0 | 0 (0) |
| calme | vbs | 140400 | 85.8 % | 0 | 0.0 | 1134 | 16 s | 0 sur 234 | 11.4 / 19.4 | 20 / 39 | 15 | 0 (0) |
| agitee | base | 140400 | 24.7 % | 15 | 4.3 | 408 | > 600 s | 134 sur 234 | 13.0 / 22.3 | 22 / 43 | 0 | 0 (0) |
| agitee | vrs | 140400 | 57.1 % | 675 | 84.3 | 4674 | 112 s | 24 sur 234 | 15.7 / 23.5 | 29 / 48 | 0 | 0 (0) |
| agitee | vbs | 140400 | 57.1 % | 675 | 84.3 | 4674 | 112 s | 24 sur 234 | 15.7 / 23.5 | 29 / 48 | 0 | 0 (0) |
| gradient | base | 140400 | 52.1 % | 157 | 21.5 | 663 | 12 s | 24 sur 234 | 12.2 / 23.5 | 22 / 49 | 0 | 0 (0) |
| gradient | vrs | 140400 | 83.3 % | 4 | 0.3 | 865 | 18 s | 0 sur 234 | 11.4 / 19.0 | 20 / 38 | 0 | 0 (0) |
| gradient | vbs | 140400 | 83.2 % | 4 | 0.3 | 865 | 18 s | 0 sur 234 | 11.4 / 19.0 | 20 / 38 | 2 | 0 (0) |
| base-saute | base | 140400 | 74.5 % | 74121 | 7083.4 | 74679 | 10 s | 0 sur 234 | 108.4 / 98.3 | 141 / 146 | 0 | 0 (0) |
| base-saute | vrs | 140400 | 62.3 % | 47159 | 5395.1 | 48266 | 20 s | 20 sur 234 | 94.6 / 86.8 | 139 / 148 | 78 | 104 (52) |
| base-saute | vbs | 140400 | 61.8 % | 46774 | 5389.3 | 48057 | 19 s | 20 sur 234 | 94.6 / 87.0 | 139 / 147 | 93 | 0 (0) |
| derive | base | 140400 | 74.5 % | 59928 | 5727.8 | 77791 | 10 s | 0 sur 234 | 50.7 / 24.2 | 73 / 50 | 0 | 0 (0) |
| derive | vrs | 140400 | 75.8 % | 50597 | 4755.0 | 64733 | 16 s | 0 sur 234 | 46.2 / 20.0 | 72 / 41 | 47 | 86 (43) |
| derive | vbs | 140400 | 75.7 % | 50626 | 4765.2 | 64882 | 16 s | 0 sur 234 | 46.2 / 20.5 | 72 / 42 | 60 | 0 (0) |
| horloge-sat | base | 140400 | 74.5 % | 163 | 15.6 | 855 | 10 s | 0 sur 234 | 12.8 / 24.3 | 23 / 50 | 0 | 0 (0) |
| horloge-sat | vrs | 140400 | 85.9 % | 0 | 0.0 | 951 | 16 s | 0 sur 234 | 11.3 / 18.8 | 20 / 38 | 0 | 0 (0) |
| horloge-sat | vbs | 140400 | 85.8 % | 0 | 0.0 | 1134 | 16 s | 0 sur 234 | 11.4 / 19.4 | 20 / 39 | 15 | 0 (0) |
| multitrajet | base | 140400 | 43.9 % | 623 | 101.1 | 10040 | 12 s | 4 sur 234 | 21.4 / 36.6 | 38 / 74 | 0 | 0 (0) |
| multitrajet | vrs | 140400 | 58.6 % | 319 | 38.7 | 2873 | 24 s | 0 sur 234 | 15.8 / 32.8 | 28 / 65 | 94 | 60 (30) |
| multitrajet | vbs | 140400 | 58.4 % | 353 | 43.0 | 3097 | 24 s | 0 sur 234 | 15.8 / 33.1 | 28 / 66 | 111 | 0 (0) |
| bas | base | 140400 | 46.9 % | 430 | 65.3 | 4071 | 10 s | 2 sur 234 | 17.6 / 35.3 | 32 / 73 | 0 | 0 (0) |
| bas | vrs | 140400 | 89.9 % | 14 | 1.1 | 1896 | 12 s | 0 sur 234 | 12.8 / 28.3 | 24 / 53 | 0 | 0 (0) |
| bas | vbs | 140400 | 89.7 % | 11 | 0.9 | 1893 | 12 s | 0 sur 234 | 12.9 / 28.2 | 24 / 54 | 9 | 0 (0) |
| coupure | base | 140400 | 64.3 % | 163 | 18.1 | 857 | 10 s | 0 sur 234 | 13.0 / 24.2 | 23 / 50 | 0 | 12870 (78) |
| coupure | vrs | 140400 | 70.7 % | 1 | 0.1 | 957 | 14 s | 0 sur 234 | 12.2 / 19.6 | 22 / 40 | 156 | 12870 (78) |
| coupure | vbs | 140400 | 72.6 % | 1 | 0.1 | 1140 | 13 s | 0 sur 234 | 12.2 / 20.7 | 22 / 43 | 204 | 0 (0) |
| saut-signal | base | 140400 | 74.2 % | 184 | 17.7 | 893 | 10 s | 0 sur 234 | 12.8 / 24.4 | 23 / 51 | 0 | 0 (0) |
| saut-signal | vrs | 140400 | 83.0 % | 99 | 8.5 | 1128 | 23 s | 0 sur 234 | 11.9 / 21.7 | 21 / 41 | 0 | 0 (0) |
| saut-signal | vbs | 140400 | 82.6 % | 99 | 8.5 | 1433 | 23 s | 0 sur 234 | 12.0 / 22.4 | 21 / 43 | 15 | 0 (0) |

Lecture, scénario par scénario :

- `calme`, `gradient` : le VRS est sûr (0 et 4 fausses), le gradient plan est bien interpolé.
- `agitee` : l'onde ionosphérique fait 675 fausses fixations et le temps de première fixation
  passe à 112 s ; 24 départs à froid sur 234 ne fixent jamais.
- `base-saute` et `derive` : voir 1.5.
- `horloge-sat` : identique à `calme` au chiffre près.
- `multitrajet` : 58 % fixé au lieu de 86 %, 319 à 353 fausses ; 94 à 111 bascules (le service
  refuse puis reprend la zone : chaque aller-retour fait repartir le rover).
- `bas` : le VRS résiste (90 %, 14 fausses) mieux que la base seule (47 %, 430 fausses) : la
  station virtuelle est fabriquée à partir de satellites que le cœur a fermés.
- `coupure` : quand la base d'ancrage se tait, le VRS n'a **pas d'ancre de repli** : il refuse,
  le rover est renvoyé vers la base la plus proche, qui est justement la base muette. 12 870
  époques sans correction, autant que la base seule. Le VBS, lui, se replie sur une base qui
  parle (0 époque sans correction) au prix de 204 bascules.
- `saut-signal` : 99 fausses fixations au lieu de 0. Le cœur réseau détecte le saut sur la
  **liaison**, mais la station virtuelle recopie les mesures de la base d'ancrage, saut compris,
  sans drapeau pour le rover (inventaire, § 2.13).

### 1.5 La base qui bouge n'est pas vue à 1 Hz

Extrait des scénarios `base-saute` et `derive` additionnés (18 passages), trois tranches :

| Tranche | Voie | Époques | Fixées | Fausses | Fausses / 10 000 | Hors 3σ | 1re fixation | Départs sans fixation | RMS plan / hauteur (mm) | 95 % plan / hauteur (mm) | Bascules | Sans correction (coupures) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0–5 km | base | 43200 | 78.6 % | 20842 | 6139.8 | 24424 | 14 s | 0 sur 72 | 82.2 / 72.3 | 135 / 138 | 0 | 0 (0) |
| 0–5 km | vrs | 43200 | 74.7 % | 19599 | 6073.3 | 22561 | 16 s | 0 sur 72 | 82.3 / 70.2 | 136 / 141 | 18 | 28 (14) |
| 0–5 km | vbs | 43200 | 74.9 % | 19683 | 6086.1 | 22965 | 15 s | 0 sur 72 | 82.2 / 71.0 | 136 / 141 | 30 | 0 (0) |
| 20–30 km | base | 43200 | 74.2 % | 20485 | 6390.4 | 23089 | 9 s | 0 sur 72 | 83.9 / 72.8 | 138 / 142 | 0 | 0 (0) |
| 20–30 km | vrs | 43200 | 63.1 % | 14138 | 5187.5 | 15888 | 18 s | 5 sur 72 | 71.5 / 62.0 | 133 / 143 | 20 | 30 (15) |
| 20–30 km | vbs | 43200 | 62.6 % | 13884 | 5131.6 | 15632 | 18 s | 5 sur 72 | 70.7 / 60.7 | 133 / 141 | 27 | 0 (0) |
| 40–50 km | base | 21600 | 70.1 % | 9636 | 6363.8 | 10625 | 9 s | 0 sur 36 | 85.0 / 70.2 | 137 / 139 | 0 | 0 (0) |
| 40–50 km | vrs | 21600 | 60.8 % | 5179 | 3941.1 | 6313 | 25 s | 6 sur 36 | 59.9 / 44.8 | 131 / 118 | 11 | 16 (8) |
| 40–50 km | vbs | 21600 | 60.8 % | 5181 | 3944.7 | 6307 | 25 s | 6 sur 36 | 59.5 / 43.8 | 131 / 114 | 11 | 0 (0) |
| > 50 km | base | 21600 | 56.8 % | 7896 | 6434.7 | 8500 | 11 s | 0 sur 36 | 85.4 / 67.8 | 141 / 137 | 0 | 0 (0) |
| > 50 km | vrs | 21600 | 57.1 % | 4072 | 3301.4 | 4494 | 20 s | 0 sur 36 | 53.5 / 46.8 | 129 / 117 | 11 | 16 (8) |
| > 50 km | vbs | 21600 | 57.0 % | 4053 | 3290.8 | 4474 | 20 s | 0 sur 36 | 53.5 / 46.6 | 129 / 116 | 11 | 0 (0) |

- Le saut de 17 cm arrive à 1 200 s et dure jusqu'à la fin : les deux tiers de l'heure sont
  faux. La dérive de 6 cm dépasse le seuil de 5 cm en fin de course et y reste.
- **Aucune des 18 scènes ne met la base centrale de côté** (journaux des passages), à la cadence
  du banc : **1 Hz**. La mesure du § 2.3 (240 passages, base à 3, 4, 5 et 6 liaisons, sans et avec
  multitrajet, à 1 Hz et à 30 s) précise ce constat, qui **n'est pas général** :
  - à l'époque d'un saut de 17 à 20 cm, **toutes** les liaisons de la base sont d'accord, quel
    que soit leur nombre : ce n'est pas le vote qui échoue ;
  - à 30 s, `ge_bases` confirme ensuite le saut en 150 s (26 cas sur 30 pour 17,6 cm) ; à 1 Hz,
    presque jamais (4 sur 30) : c'est l'étape de confirmation qui dépend de la cadence ;
  - pour un saut de 35 cm, les liaisons n'ont plus de variation à l'époque du saut (le cœur
    relâche les satellites dont le résidu dépasse 3 cm) : rien ne se déclenche, à 1 Hz comme à
    30 s (3 cas vus sur 60) ;
  - la dérive lente n'est jamais vue : `ge_bases` juge un saut d'une époque à la suivante, par
    conception (la dérive relève de l'ajustement quotidien).
- À l'inverse, la surveillance a mis de côté une base **qui n'avait pas bougé** dans 7 passages
  sur 90 (réseaux de 60 et 95 km, vers 2 500 s, à 1 Hz).
- La station témoin n'est pas dans cette ligne de référence (elle demande une base de plus dans
  chaque triangle) ; elle voit mal un déplacement lent (`docs/vrs/essai-repli.md`). Elle entrera
  au banc à l'étape 2 ter.

C'est la première cible de l'étape 2 : une base qui bouge doit être détectée **avant** de
produire une fausse fixation, à la cadence du service (1 Hz).

### 1.6 Limites de cette ligne de référence

- **Simulation seulement**, terrain plat, antennes sans calibration, pas de biais de code entre
  familles de récepteurs. Les données réelles ont montré un biais de hauteur lié à l'altitude de
  l'ancre que ce banc ne reproduit pas.
- **Un seul rover d'évaluation**, celui du dépôt ; son sigma est optimiste.
- **Rover immobile** (filtre cinématique) : les bascules comptées viennent du service, pas d'un
  déplacement. Le rover qui roule viendra avec l'étape 3 (continuité).
- **Trois graines** : les fausses fixations arrivent par épisodes ; un épisode de plus ou de moins
  change les comptes. Les écarts de moins d'un facteur deux entre voies ne sont pas significatifs.
- **Cadence du nouvel essai après repli** (10 s) : supposée, le caster n'a pas été lu.
- **Pas de station témoin**, pas de mise en trames RTCM (le rover lit les mesures avant
  l'encodeur).
- **Compilé et joué avec clang 18 seulement** : gcc-14 n'est pas installé sur ce PC.

### 1.7 Refaire la mesure

```sh
cd c_port/vbs-plus
make CC=clang-18
BANC=build/clang-18/vp_banc TACHES=5 sh banc/lancer.sh     # 90 passages, environ une heure
build/clang-18/vp_banc bilan resultats/brut/calme-*.txt resultats/brut/agitee-*.txt \
    resultats/brut/gradient-*.txt                           # tableau 1.3
build/clang-18/vp_banc bilan resultats/brut/*.txt           # tableau 1.4
```

Les passages sont reproductibles : mêmes graines, mêmes compteurs.

## 2. Étape 2, partie 1 : veille d'intégrité des bases

Mesuré le 21/11/2026, simulation seulement. Code : `c_port/vbs-plus/src/vp_veille.c` (veille),
`src/vp_champ.c` (courbure), voie `vbs+` du banc. Cadre : la procédure DIA (détection,
identification, adaptation) demandée par la mission.

### 2.1 En bref

- **Base qui saute** : vue **à la seconde même** dans les 9 scènes du banc et dans les 240
  passages de l'essai des liaisons (3 à 6 liaisons, sans et avec multitrajet, sauts de 12 à
  35 cm), deux fois : par ses voisines, et **par elle seule** (différence temporelle de phase,
  sixième piste), à 4 mm près et sans fausse alerte (§ 2.3 bis). Plus petit saut vu : 3,5 cm (2,6 cm en plan) ; en dessous de 2,8 cm il n'est pas vu, et
  il ne fait pas de fausse fixation.
- **Base qui dérive** : vue quand le déplacement atteint **2,9 à 4,0 cm** pour 1,5 à 6 mm/min
  (avant le seuil de 5 cm d'une fausse fixation) ; vue vers 5 à 6 cm entre 12 et 600 mm/min
  (quelques secondes trop tard) ; à la seconde au-delà de 2 cm par seconde.
- **Aucune base immobile écartée** dans les 99 passages du banc final, ni dans les 240
  passages de l'essai des liaisons.
- **Effet sur le rover** (scénarios `base-saute` et `derive`) : de 97 756 fausses
  fixations (VRS actuel) à **132** (VBS+), sur 18 passages. Ce qui reste vient du
  rover lui-même, replié sur une base réelle lointaine (§ 2.4).
- **Entiers du réseau** contre la vérité du simulateur : après le saut d'une base, le cœur de
  référence sert 354 148 entiers faux ; nourri par la veille, **aucun**. Dans les scénarios
  d'atmosphère, aucun entier n'est faux, ni dans l'un ni dans l'autre. Avec un signal faux, le
  cœur en sert 171 278 tant que le signal reste dans les mesures (réglage livré) ; aucun
  quand la veille le retire (§ 2.5, § 2.6).
- **Un signal qui devient faux** (nouveau scénario `signal-faux`) : le couple (base, satellite,
  bande) est identifié et mis en quarantaine quand le biais atteint **2 à 3 cm**, sur la bonne
  bande. Mais **retirer** ce signal des corrections ajoute des fausses fixations dans ce banc
  (§ 2.5) : par la règle de la mission, la quarantaine est livrée **détectée et annoncée**, sans
  retrait par défaut.
- **Sauts de cycle non déclarés** : les 36 sauts du scénario `saut-signal` sont vus à la seconde
  et marqués sur le bon signal ; sans effet mesurable sur le rover dans ce banc.
- **Fausses fixations à moyenne distance** (`agitee`) : la sonde du banc montre qu'elles viennent
  de l'**interpolation** (le champ n'est pas plan), pas d'entiers faux du réseau. Un indicateur
  de courbure les prévoit ; il n'est pas encore dans la voie par défaut (§ 2.7, étape 3).
- **Non retenu** : l'anticipation du retard du filtre par la vitesse (écarte à tort une base
  sous fort multitrajet) ; le retrait des signaux en quarantaine (§ 2.5).
- **Surveillance actuelle (`ge_bases`)** : le « jamais détecté » de l'étape 1 est propre à 1 Hz ;
  le mécanisme trouvé par C-4 sur données réelles (satellites relâchés, géométrie d'un seul côté,
  une liaison qui casse l'unanimité) se retrouve au banc (§ 2.3, § 2.3 bis).
- **Pas fait dans cette partie** : filtrage sidéral, garde du témoin, test de fermeture en mètres,
  validation à taux d'échec fixe en service (§ 2.10).

### 2.2 Ce que fait la veille

La veille lit les mesures brutes de toutes les bases **avant** le cœur réseau. Elle rend les bases
à écarter, les couples (base, satellite, bande) en quarantaine, et des mesures « propres » : les
sauts de cycle non déclarés y sont marqués ; une base écartée s'y tait. Le cœur réseau et la
fabrication (les modules portés, inchangés) ne voient que ces mesures.

| Étage | Ce qui est testé | Ce qu'il voit |
|---|---|---|
| À la source (une base seule) | combinaison sans géométrie, Melbourne-Wübbena, code moins phase, Doppler contre variation de phase | saut de cycle, même sans voisine |
| Base seule, d'une époque à la suivante | différence temporelle de (phase − modèle), ajustement « horloge + pas d'antenne » (§ 2.3 bis) | pas de l'antenne à l'époque même, sans voisine ; saut de cycle |
| Entre bases, d'une époque à la suivante | différence entre deux bases de (phase − modèle), bande par bande ; ajustement « horloge + pas d'antenne » | un écart sur un seul signal : saut de cycle ; un écart cohérent sur tous les satellites : pas de l'antenne |
| Entre bases, dans le temps | filtre de Kalman par liaison sur la combinaison sans ionosphère : déplacement relatif, écart troposphérique, horloge, une ambiguïté flottante par satellite | dérive de l'antenne ; biais lent d'un signal |
| Consensus | une faute vue par toutes les liaisons d'une base, et pas par les autres liaisons de ses voisines, est à cette base ; le déplacement d'une base est la médiane de ce que voient ses liaisons | à qui est la faute |

**Procédure DIA** dans le filtre de chaque liaison, à chaque époque, **avant** la mise à jour :

1. *Détection* : somme des innovations normalisées au carré (test global, loi du χ²). Mesuré sans
   panne : 1,2 par mesure en médiane, pour 1 attendu.
2. *Identification* : d'abord l'hypothèse « l'antenne a bougé » (les résidus prédits de tous les
   satellites portent un même déplacement), puis le test local de chaque mesure (résidu prédit sur
   son écart-type, seuil de 5).
3. *Adaptation* : le déplacement commun est rendu à l'état ; une mesure hors tolérance est écartée
   de l'époque ; un arc qui a sauté repart avec une ambiguïté neuve.
4. *Innovations cumulées* (test de Page, des deux côtés) pour le biais lent que chaque époque
   laisse passer.

**Biais minimal détectable** (puissance 80 %) :

| Faute | Calculé | Mesuré au banc |
|---|---|---|
| biais sur une mesure sans ionosphère, une époque | 7,1 cm en médiane (5,84 écarts-types du résidu prédit) : 2,8 cm sur la première bande, 4,6 cm sur la seconde | |
| biais lent sur un signal (innovations cumulées) | | entrée en quarantaine à 2,0 à 2,7 cm de biais (§ 2.5) |
| saut de l'antenne d'une base | | 3,5 cm vu à la seconde ; 2,8 cm non vu (§ 2.4) |
| dérive de l'antenne d'une base | | vue entre 2,9 et 4,0 cm jusqu'à 6 mm/min (§ 2.4) |

### 2.3 Combien de liaisons ? L'hypothèse de C-4, vérifiée au banc

Retour de C-4 (21/11) : sur données réelles à 30 s, `ge_bases` voit un saut de 12 à 20 cm sur
AGDE (3 liaisons) en 2,5 minutes, malgré le multitrajet ; hypothèse : la règle exige que
**toutes** les liaisons voient le saut, donc plus une base a de voisines, plus la détection est
fragile.

**Ce que dit le code** (`ge_bases.c`, fonction `commune`) : à l'époque du saut, chaque liaison de
la base qui a une variation doit la voir à plus de 10 cm le long de la direction médiane, avec un
travers borné. Une seule liaison en désaccord annule le déclenchement. L'hypothèse est exacte sur
la règle.

**Essai** : la même base saute, avec 3, 4, 5 et 6 liaisons (base du bord : 3 liaisons, plus 1 à 3
liaisons de surveillance vers ses non-voisines ; base centrale : 6 liaisons), sans puis avec le
multitrajet de site, pour quatre tailles de saut, trois graines, à 1 Hz et à 30 s : 240 passages
(réseau de 30 km). À chaque époque, le banc compte les liaisons « d'accord » au sens de `ge_bases`.

| Cadence | Saut | Multitrajet | `ge_bases` : base mise de côté | Toutes les liaisons d'accord à l'époque du saut | Veille (VBS+) : base écartée | Fausses mises de côté (`ge_bases` / veille) |
|---|---|---|---:|---:|---:|---:|
| 1 Hz | 12,3 cm | sans | 0 sur 15 | 1 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 12,3 cm | avec | 0 sur 15 | 1 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 17,6 cm | sans | 1 sur 15 (150 s) | 15 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 17,6 cm | avec | 3 sur 15 (150 s) | 15 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 20,2 cm | sans | 2 sur 15 (150 s) | 11 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 20,2 cm | avec | 3 sur 15 (150 s) | 11 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 35,1 cm | sans | 1 sur 15 (153 s) | 0 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 1 Hz | 35,1 cm | avec | 2 sur 15 (150 à 154 s) | 0 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 12,3 cm | sans | 4 sur 15 (150 s) | 4 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 12,3 cm | avec | 4 sur 15 (150 s) | 4 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 17,6 cm | sans | 13 sur 15 (150 s) | 15 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 17,6 cm | avec | 13 sur 15 (150 s) | 15 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 20,2 cm | sans | 10 sur 15 (150 s) | 15 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 20,2 cm | avec | 10 sur 15 (150 s) | 15 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 35,1 cm | sans | 0 sur 15 | 0 sur 15 | 15 sur 15 (0 s) | 0 / 0 |
| 30 s | 35,1 cm | avec | 0 sur 15 | 0 sur 15 | 15 sur 15 (0 s) | 0 / 0 |

Par nombre de liaisons, saut de 17,6 cm (sans et avec multitrajet réunis, 6 passages par case) :

| Liaisons de la base | 1 Hz : `ge_bases` | 1 Hz : toutes d'accord au saut | 30 s : `ge_bases` | 30 s : toutes d'accord au saut |
|---|---:|---:|---:|---:|
| 3 (base du bord) | 2 sur 6 | 6 sur 6 | 5 sur 6 | 6 sur 6 |
| 4 | 0 sur 6 | 6 sur 6 | 6 sur 6 | 6 sur 6 |
| 5 | 2 sur 6 | 6 sur 6 | 5 sur 6 | 6 sur 6 |
| 6 (base du bord + 3 liaisons de surveillance) | 0 sur 6 | 6 sur 6 | 4 sur 6 | 6 sur 6 |
| 6 (base centrale) | 0 sur 6 | 6 sur 6 | 6 sur 6 | 6 sur 6 |

Lecture :

- **Le nombre de liaisons n'est pas le facteur, pour un saut de 17 à 20 cm** : à l'époque du saut,
  toutes les liaisons présentes sont d'accord, à 3 comme à 6 liaisons, sans comme avec
  multitrajet, à 1 Hz comme à 30 s.
- **La cadence est le facteur** : à 30 s, `ge_bases` confirme le saut de 17,6 cm en 150 s (26 cas
  sur 30), ce qui recoupe la mesure de C-4 sur AGDE ; à 1 Hz, il ne le confirme que 4 fois sur 30.
  Le déclenchement a lieu, c'est la confirmation qui échoue. Le « jamais détecté » du § 1.5 est
  donc propre à 1 Hz.
- **L'hypothèse se vérifie près du seuil** (saut de 12 cm, pour un seuil de 10 cm) : l'accord
  n'est plus que partiel (par exemple 5 liaisons sur 6, ou 2 sur 5), et la règle « toutes »
  bloque : toutes les liaisons ne sont d'accord que 2 fois sur 30 à 1 Hz, 8 fois sur 30 à 30 s.
- **Saut de 35 cm** : à l'époque du saut, aucune liaison n'a de variation (le cœur a relâché les
  satellites) : ni « toutes » ni un vote ne peuvent déclencher. 3 cas vus sur 60.
- Le multitrajet de site ne change presque rien à ces comptes.

**Règle de vote, k liaisons sur n** (mesurée sur le déclenchement seulement : l'étape de
confirmation de `ge_bases` n'est pas refaite ici, puisque ce module n'est pas modifié) :

(Dans ce premier décompte, le vote lit les variations des liaisons avec la marge « lente » de
`ge_bases` ; la seconde matrice, au § 2.3 bis, les lit exactement comme lui à 1 Hz. Les colonnes
`ge_bases` et veille ne sont pas concernées.)

| Cadence | Saut | « Toutes » (règle actuelle) | Vote à 2 | Vote à 3 | Majorité | `ge_bases` complet (avec confirmation) | Veille |
|---|---|---:|---:|---:|---:|---:|---:|
| 1 Hz | 12,3 cm | 2 sur 30 | 28 sur 30 | 22 sur 30 | 28 sur 30 | 0 sur 30 | 30 sur 30 |
| 1 Hz | 17,6 cm | 30 sur 30 | 30 sur 30 | 30 sur 30 | 30 sur 30 | 4 sur 30 | 30 sur 30 |
| 1 Hz | 20,2 cm | 22 sur 30 | 30 sur 30 | 28 sur 30 | 30 sur 30 | 5 sur 30 | 30 sur 30 |
| 1 Hz | 35,1 cm | 0 sur 30 | 0 sur 30 | 0 sur 30 | 0 sur 30 | 3 sur 30 | 30 sur 30 |
| 30 s | 12,3 cm | 8 sur 30 | 22 sur 30 | 15 sur 30 | 17 sur 30 | 8 sur 30 | 30 sur 30 |
| 30 s | 17,6 cm | 30 sur 30 | 30 sur 30 | 30 sur 30 | 30 sur 30 | 26 sur 30 | 30 sur 30 |
| 30 s | 20,2 cm | 30 sur 30 | 30 sur 30 | 30 sur 30 | 30 sur 30 | 20 sur 30 | 30 sur 30 |
| 30 s | 35,1 cm | 0 sur 30 | 0 sur 30 | 0 sur 30 | 0 sur 30 | 0 sur 30 | 30 sur 30 |

- Un vote à **3 liaisons** (ou à la majorité) déclenche sur le saut de 12 cm 2 fois plus souvent
  que « toutes » à 30 s, 11 fois plus souvent à 1 Hz, et ne perd rien à 17–20 cm.
- Son prix : des déclenchements hors saut, que la confirmation devrait écarter. À 3 liaisons :
  631 sur 2,52 millions de (base, époque) à 1 Hz, 59 sur 84 000 à 30 s ;
  à 2 liaisons, cinq à huit fois plus. À 4 liaisons : 128 et 7.
- **Identification par test local (DIA, la veille de ce chantier)** : 240 détections sur 240, à la
  seconde du saut, à toutes les tailles (12 à 35 cm), **aucune fausse mise de côté**. Elle ne
  dépend ni du relâchement des satellites par le cœur (elle lit les mesures brutes) ni d'un accord
  de toutes les liaisons (médiane).
- `ge_bases` n'a fait aucune fausse mise de côté dans ces 240 passages (réseau de 30 km).

Pour C-4 : (1) à 1 Hz, c'est la confirmation qui est à revoir, pas le vote ; (2) un vote à 3
liaisons ou à la majorité aiderait près du seuil ; (3) un grand saut (35 cm) échappe aux deux
parce que les variations disparaissent à l'époque du saut ; (4) la dérive lente demande un autre
outil (filtre dans le temps ou test cumulatif), comme il le dit.

### 2.3 bis Le mécanisme, la règle robuste et la différence temporelle (retours de C-4, sixième piste)

Seconde matrice : 288 passages (144 par cadence) et 54 passages sans panne (27 par cadence). Ce
sont les 240 de l'essai des liaisons, plus deux cas rejoués d'après les données réelles de C-4 : une **liaison faible** (une
voisine au fort multitrajet, base à 3 puis 6 liaisons : le cas « AGDE ») et une **liaison qui lit
le saut à l'envers** (base à 3 puis 5 liaisons : le cas « STMR »). À 30 s, la veille est mise à
la même cadence que `ge_bases`.

**Le mécanisme de C-4 se retrouve-t-il ?** À l'époque du saut, sur les liaisons de la base
(12 satellites corrigés avant le saut) :

| Saut | Satellites relâchés par le cœur (médiane / maximum) | Ceux qui restent : plus grand secteur d'azimut vide (médiane / maximum) | Dilution de précision (médiane / maximum) | Géométrie refusée |
|---|---|---|---|---|
| 12,3 cm | 1 / 3 | 103° / 111° | 1,5 / 1,8 | 0 sur 144 |
| 17,6 cm | 3 / 4 | 108° / 112° | 1,7 / 2,8 | 0 sur 144 |
| 20,2 cm | 4 / 5 | 108° / 210° | 1,8 / 4,2 | 16 sur 144 |
| 35,1 cm | 6 / 7 | 210° / 213° | 16,9 / 30,7 | 144 sur 144 |

- **Oui pour le premier défaut** : le cœur relâche comme des sauts de cycle les satellites qui
  portent le déplacement, d'autant plus que le saut est grand (1 sur 12 à 12 cm, la moitié à
  35 cm).
- **Oui pour le second, sur le grand saut** : à 35 cm, les satellites qui restent sont tous du
  même côté du ciel (210° sans satellite, dilution de 17) ; c'est pourquoi ni `ge_bases` ni un
  vote ne lisent rien de juste. De 12 à 20 cm, la géométrie reste bonne dans la constellation du
  banc : là, l'échec vient des liaisons qui se lisent mal entre elles.
- **Quelle liaison bloque ?** Sur les 81 échecs de `ge_bases` à 1 Hz où une confirmation a été
  tentée : aucune liaison ne bloque dans 14 cas (l'échec vient d'ailleurs : désignation par
  l'ajustement), **une seule dans 28**, deux dans 17, trois ou plus dans 22 ; au moins une liaison
  n'est pas lue dans 28. À 30 s, sur 21 échecs : 14, 4, 3 et 0. Le cas « une seule liaison casse
  l'unanimité » est bien le plus fréquent à 1 Hz, mais dans la moitié des cas plusieurs liaisons
  lisent mal : à 1 Hz, dans un passage de ce banc, une marche de 17,6 cm est lue entre 7 et
  31 cm selon la liaison.
- **Plus de liaisons, moins de détections, à 1 Hz** (sauts de 17,6 et 20,2 cm, 12 passages par
  case) : `ge_bases` voit 5, 2, 2, 0 et 0 sauts pour 3, 4, 5, 6 liaisons (bord) et 6 liaisons
  (centre). L'hypothèse de C-4 se vérifie donc à 1 Hz. À 30 s : 7, 10, 9, 8 et 12.

**Quatre règles comparées**, sur les mêmes passages. *Règle robuste* : sur les mêmes lectures que
`ge_bases`, déplacement ajusté par moindres carrés sur toutes les liaisons du réseau
(`ge_network_adjust`), retrait de la liaison qui contredit le plus (test local) jusqu'à 3 cm
d'accord, contrôle de géométrie (au moins 5 satellites, dilution de 6 au plus, pas plus de 180°
d'azimut vide ; C-4 retient un affaiblissement horizontal de 5, critère voisin), et position
**refusée** si les liaisons gardées s'écartent encore de plus de 2 cm. *Différence temporelle* :
la base seule, sans voisine (voir plus bas). *Combinée* : la différence temporelle déclenche,
l'ajustement du réseau confirme. *Veille* : la règle livrée (pas vu entre bases et filtre par
liaison).

À 1 Hz (120 passages ; erreur de la position proposée en cm, médiane / maximum) :

| Saut | `ge_bases` | Règle robuste | Différence temporelle seule | Combinée | Veille |
|---|---|---|---|---|---|
| 12,3 cm | 0 sur 30 | 12, toutes positions refusées | 30 (0,4 / 0,8) | 14 confirmées | 30 (0,5 / 0,8) |
| 17,6 cm | 4 (5,1 / 6,3) | 15, toutes refusées | 30 (0,4 / 0,8) | 15 | 30 (0,5 / 0,8) |
| 20,2 cm | 5 (6,9 / 10,8) | 16, toutes refusées | 30 (0,4 / 0,8) | 16 | 30 (0,5 / 0,8) |
| 35,1 cm | 3 (18,5 / 72,2) | 0 | 30 (0,4 / 0,7) | 0 | 30 (0,5 / 0,9) |
| délai | 150 s | 150 s | 0 s | 150 s | 0 s |
| fausses mises de côté (120 passages) | 0 | 252 | 0 | 0 | 0 |
| sans panne, 27 passages avec multitrajet | 2 | 60 | 0 | 0 | 0 |

À 30 s (120 passages) :

| Saut | `ge_bases` | Règle robuste | Différence temporelle seule | Combinée | Veille |
|---|---|---|---|---|---|
| 12,3 cm | 8 (3,1 / 3,6) | 16, dont 5 positions proposées (2,2 / 2,4) | 12 (0,9 / 2,2) | 12, dont 4 proposées (2,2 / 2,4) | 30 (0,3 / 0,7) |
| 17,6 cm | 26 (2,8 / 5,7) | 25, dont 5 proposées (2,5 / 2,8) | 30 (2,4 / 3,1) | 25, dont 5 proposées (2,5 / 2,8) | 30 (0,4 / 0,7) |
| 20,2 cm | 20 (2,6 / 5,2) | 12, dont 5 proposées (3,1 / 3,4) | 30 (2,4 / 3,2) | 13, dont 4 proposées (2,9 / 3,1) | 30 (0,4 / 0,7) |
| 35,1 cm | 0 | 0 | 30 (2,4 / 3,5) | 0 | 30 (0,3 / 0,7) |
| délai | 150 s | 150 s | 0 s | 150 s | 0 s |
| fausses mises de côté (120 passages) | 0 | 3 | 0 | 0 | 0 |
| sans panne, 27 passages avec multitrajet | 0 | 10 | 0 | 0 | 0 |

Les deux cas rejoués (6 passages chacun ; sauts de 12,3 et 17,6 cm) :

| Cas | Cadence | `ge_bases` | Règle robuste | Différence temporelle seule | Combinée | Veille |
|---|---|---|---|---|---|---|
| liaison faible, base à 3 liaisons (« AGDE ») | 1 Hz | 2 | 3 | **6** (0,4 / 0,5 cm) | 3 | 6 |
| liaison faible, base à 6 liaisons | 1 Hz | 0 | 2 | **6** (0,7 / 0,8) | 2 | 6 |
| liaison qui lit à l'envers, 3 liaisons (« STMR ») | 1 Hz | 0 | 2 | **6**, dans le bon sens (0,4 / 0,5) | 1 | 6 |
| liaison qui lit à l'envers, 5 liaisons | 1 Hz | 0 | 2 | **6**, dans le bon sens (0,4 / 0,5) | 2 | 6 |
| liaison faible, base à 3 liaisons | 30 s | 1 | 3 | 4 (2,0 / 3,2) | 3 | 6 |
| liaison faible, base à 6 liaisons | 30 s | 3 | 5 | 5 (2,3 / 2,7) | 5 | 6 |
| liaison qui lit à l'envers, 3 liaisons | 30 s | 0 | 2 | 4 (1,9 / 3,1) | 3 | 6 |
| liaison qui lit à l'envers, 5 liaisons | 30 s | 0 | 5 | 4 (1,9 / 3,1) | 4 | 6 |

Dans ce banc, la liaison inversée empêche `ge_bases` de voir la base qui a sauté (0 sur 12 à
chaque cadence) ; elle ne fait mettre de côté aucune voisine (le cas réel de STMR, mise de côté
sur un faux saut, ne se reproduit pas ici : les voisines ont trois liaisons).

Lecture :

- **La règle robuste voit plus que l'unanimité**, à 1 Hz (43 sauts sur 120 contre 12) comme à
  30 s près du seuil (16 contre 8 à 12 cm). **Mais déclenchée sur les lectures des liaisons, elle
  n'est pas utilisable à 1 Hz** : 252 fausses mises de côté dans la matrice, 60 sur 27 passages
  sans panne. Le contrôle de géométrie n'y change rien (la géométrie est bonne) ; ce sont les
  lectures elles-mêmes, à 1 Hz, qui sont trop dispersées. Elle refuse alors toutes ses positions,
  à raison : leur erreur est de 6 à 14 cm en médiane.
- **À 30 s, elle est raisonnable** : 53 sauts vus contre 54, 13 fausses mises de côté sur les 147
  passages de la matrice et sans panne (contre 0), et les positions qu'elle accepte de proposer sont justes à 2 à 3 cm
  (3,4 cm au pire) ; celles de `ge_bases` le sont à 2,6 à 3,1 cm (5,7 cm au pire).
- **La différence temporelle sur la base seule est le contrôle qui voit le saut avant que le
  cœur n'efface les satellites** : à 1 Hz, 120 sauts sur 120 à l'époque même, de 12 à 35 cm, à
  **4 mm près** (8 mm au pire), avec 3 comme avec 6 liaisons, avec une liaison faible ou
  inversée, et **aucune fausse alerte** : ni dans la matrice, ni sur 27 heures-passages sans
  panne avec multitrajet (7 bases chacun).
- À 30 s, son bruit est plus grand (voir plus bas) et son seuil monte à 11 cm : elle voit tout
  à partir de 17,6 cm (90 sur 90, à 2,4 cm près), 12 sauts de 12,3 cm sur 30, sans fausse alerte.
- **Combinée** (la différence temporelle déclenche, l'ajustement du réseau confirme) : aucune
  fausse mise de côté, à 1 Hz comme à 30 s ; mais la confirmation par le réseau échoue aussi
  souvent que la règle robuste (45 sur 120 à 1 Hz), parce qu'elle lit les mêmes liaisons. Le bon
  partage des rôles, mesuré ici, est l'inverse de celui attendu : **c'est la différence temporelle
  qui chiffre le mieux** (4 mm), l'ajustement du réseau ne servant qu'à confirmer que la base
  reste déplacée.
- **La veille livrée** (pas vu entre bases à la même époque, puis filtre par liaison) fait jeu
  égal à 1 Hz et mieux à 30 s (120 sur 120, à 3 à 4 mm) : entre deux bases, les horloges des
  satellites et l'atmosphère commune s'annulent. Elle dépend d'au moins une voisine saine ; la
  différence temporelle n'en dépend d'aucune. Les deux sont dans `vp_veille`.

**La différence temporelle, en détail** (`vp_veille`, étage « base seule ») : d'une époque à la
suivante, la phase moins le modèle (distance à la position connue, troposphère, horloge du
satellite) ne doit changer que de l'horloge du récepteur ; ce qui suit la direction de visée est
un déplacement de l'antenne, ce qui reste sur un seul signal est un saut de cycle. Trois
corrections se sont révélées nécessaires au banc, chacune mesurée :

| Terme | Effet sans correction (base immobile) | Correction |
|---|---|---|
| horloge relativiste des satellites (−2 r·v / c²) | vitesse apparente de 5 mm/s | ajoutée au modèle |
| variation de l'ionosphère | 1,6 mm/s en plan | lue sur la combinaison sans géométrie, lissée sur 30 s |
| marche de l'horloge de chaque satellite, hors message radiodiffusé (jusqu'à 1 mm/s dans le simulateur) | 1 mm/s, et des cumuls de 34 cm en 5 minutes | médiane sur les bases, satellite par satellite : ne dépend d'aucune liaison en particulier |

| Mesure (bases immobiles, avec multitrajet) | 1 Hz | 30 s |
|---|---|---|
| bruit d'une époque, est / nord / haut | 1,4 / 1,8 / 3,4 mm | 7,5 / 10 / 21 à 28 mm |
| seuil du pas (2 cm × racine de la durée) | 2 cm | 11 cm |
| faux pas | 0 (27 passages) | 0 (27 passages) |
| sauts de cycle sans drapeau (scénario `saut-signal`, l'autre détecteur coupé) | 12 vus sur 12, à la seconde | non mesuré |
| faux sauts de cycle (6 passages sans panne) | 0 | non mesuré |
| plus grand cumul en plan sans panne, sur 60 s / 300 s | 4 cm / 6 cm | |

- **Dérives** : le cumul ne fait pas mieux que le filtre par liaison. Une dérive de 3 mm/min ne
  s'y voit pas (1,5 cm en 5 minutes, sous le bruit de 6 cm) ; à 12 mm/min le cumul atteint 7 cm,
  à 60 mm/min 28 cm. La différence temporelle est l'outil des sauts ; la dérive lente reste au
  filtre (§ 2.4) ou à un test cumulatif sur les liaisons.
- Le marquage des sauts de cycle par la différence temporelle (`td_seul_sauts`) et l'exclusion
  immédiate d'une base sur son seul pas (`td_seul_ecarte`) sont des réglages, **éteints** : la
  veille écarte déjà la base à la même époque par ses voisines, et le banc ne montre pas de gain à
  les allumer. Le pas vu par la base seule est annoncé (événement) et sert de déclencheur.

Pour C-4 : (1) son mécanisme se retrouve ici, nettement pour le grand saut ; (2) à 1 Hz, une règle
robuste nourrie des lectures actuelles des liaisons multiplie les fausses mises de côté : il faut
soit de meilleures lectures (son test « déplacement » avant de relâcher), soit un autre
déclencheur ; (3) la différence temporelle est ce déclencheur : elle voit le saut à l'époque
même, dans le bon sens, à 4 mm, sans voisine et sans fausse alerte à 1 Hz.

### 2.4 Base qui saute, base qui dérive : plus petite faute vue

Réseau de 60 km, trois graines par ligne ; la base centrale est dérangée.

| Saut (en plan / en hauteur) | Vu | Délai |
|---|---|---|
| 1,4 cm (1,0 / 1,0) | non (0 sur 3) | – |
| 2,1 cm (1,5 / 1,4) | non (0 sur 3) | – |
| 2,8 cm (2,0 / 1,9) | non (0 sur 3) | – |
| 3,5 cm (2,6 / 2,4) | oui (3 sur 3) | 0 s |
| 5,3 cm, 8,8 cm, 17,6 cm | oui (3 sur 3 chacun) | 0 s |

Les sauts non vus sont sous les seuils d'une fausse fixation (5 cm en plan) : le rover de la voie
`vbs+` n'en a aucune dans ces passages.

| Vitesse de dérive | Déplacement vrai au moment où la base est écartée |
|---|---|
| 1 mm/min (2 cm au total) | non vue ; sans danger (2 cm) |
| 1,5 mm/min | 2,9 à 3,0 cm (3 graines) |
| 2 mm/min | 3,0 à 3,1 cm |
| 3 mm/min | 3,3 à 3,4 cm |
| 6 mm/min | 3,9 à 4,0 cm |
| 12 mm/min | 5,0 cm |
| 30 mm/min | 5,6 cm |
| 60 mm/min | 5,0 cm |
| 180 mm/min (3 mm/s) | 4,8 cm |
| 600 mm/min (1 cm/s) | 6,0 cm (6 s) |
| 1 800 mm/min (3 cm/s) | 3,0 cm (1 s : c'est un pas) |

(De 12 à 1 800 mm/min : une graine, réglages livrés.)

- **Jusqu'à 6 mm/min**, la base est écartée avant 5 cm : aucune fausse fixation due à la dérive.
- **De 12 à 600 mm/min**, elle est écartée entre 4,8 et 6 cm : quelques secondes de corrections
  fausses restent possibles (3 à 7 époques fausses de plus dans ces passages). C'est la limite
  actuelle, à lever (§ 2.10).
- Ce qui reste de fausses fixations dans la voie `vbs+` après l'exclusion ne vient pas des
  corrections : toutes les zones du banc contiennent la base centrale, donc le rover est replié
  sur une base réelle à 27 à 95 km, et c'est lui qui fixe parfois faux sur cette ligne longue
  (un épisode de 54 s dans un passage sur trois). Reconstruire le maillage sans la base écartée
  est un chantier de l'étape 3.

**Seuils d'exclusion** (mesurés) : sans aucune panne, le déplacement estimé d'une base immobile
atteint au plus 19 mm en plan et 32 mm en hauteur sur les 99
passages du banc final (réseaux de 30 à 95 km, fort multitrajet compris). Seuils retenus : 25 mm
en plan, 45 mm en hauteur.

### 2.5 Signaux : sauts de cycle et signal qui devient faux

**Sauts de cycle sans drapeau** (`saut-signal`, 9 passages, 4 sauts chacun) : 36 vus
sur 36, à la seconde, par la combinaison sans géométrie, sur la bonne bande. Sauts marqués dans
les autres scénarios : 2 dans `bas`. La voie `vbs+` fait pourtant exactement comme la
voie `vrs` dans ce scénario : le cœur réseau et le rover voyaient déjà ces sauts eux-mêmes.
Mesuré, sans effet dans ce banc ; gardé (il ne coûte rien et sert une base sans voisine).

**Un signal qui devient faux** (`signal-faux`, demandé par le propriétaire) : la phase d'une seule
bande d'un satellite haut de la base centrale glisse, sans saut ni drapeau : GPS bande 1 à
0,5 mm/s jusqu'à 8 cm, puis retour ; Galileo bande 7 à 0,3 mm/s jusqu'à 6 cm. Dans le réseau de
30 km, graine 1 : entrée en quarantaine à 841 s (biais de 2,0 cm) sur la bande 1, et à 2 491 s
(2,7 cm) sur la bande 7 ; sortie 600 s après le retour du signal. Sur les 9 passages :
20 entrées en quarantaine, toutes à la base centrale.

**Que faire d'un signal en quarantaine ?** Mesuré sur trois scénarios (27 passages par ligne) :

| Traitement | `signal-faux` : fixées / fausses | `multitrajet` : fixées / fausses | `bas` : fixées / fausses |
|---|---|---|---|
| VRS actuel (référence) | 52,1 % / 216 | 58,6 % / 319 | 89,9 % / 14 |
| annoncer seulement (**livré**) | 52,1 % / 216 | 59,7 % / 310 | 89,9 % / 14 |
| retirer la bande fautive | 74,5 % / 1 572 | 14,3 % / 2 118 | 92,6 % / 2 |
| retirer le satellite, base appauvrie hors service | 75,4 % / 1 209 | 42,7 % / 1 137 | 92,6 % / 2 |
| idem, et faire repartir le rover à l'alerte | 68,4 % / 653 | 38,2 % / 1 008 | 73,7 % / 3 |
| idem, seulement pour un satellite au-dessus de 30° | 68,4 % / 653 | 40,7 % / 706 | 92,6 % / 2 |

- Retirer le signal **augmente le taux de fix** (52 → 75 %) mais **multiplie les fausses
  fixations** dans deux scénarios sur trois. Deux causes mesurées : le rover a déjà fixé sur le
  signal faux avant l'alerte (1 cm de biais lui suffit quand il n'a que 6 satellites) et garde
  son erreur ; et retirer un satellite le fragilise, la constellation du banc étant mince (5 à
  10 satellites, GPS et Galileo). Le faire repartir à l'alerte divise les fausses fixations par
  deux, sans revenir au niveau de la référence.
- Dans `multitrajet`, la base centrale perd tant de satellites que le réseau ne peut plus servir
  de station virtuelle.
- Dans `bas`, le retrait gagne (14 → 2 fausses, +2,7 points de fix).
- **Décision** (règle de la mission : pas une fausse fixation de plus) : la quarantaine est
  **détectée, attribuée et annoncée**, mais le signal reste dans les mesures. Le retrait reste un
  réglage (`retirer_quarantaines`, `quarantaine_satellite`), à remesurer avec une constellation
  complète et sur données réelles. Piste suivante : **réparer** le signal (la veille estime son
  biais) au lieu de le retirer.

**Rapport signal/bruit et Doppler** : le simulateur donne un rapport signal/bruit constant et pas
de Doppler ; ces deux contrôles sont prouvés par des essais propres au C sur des mesures
modifiées (signal 15 dB sous celui des voisines : quarantaine en 10 s ; phase qui ne suit plus
son Doppler : saut marqué), pas par le banc.

### 2.6 Les entiers du réseau contre la vérité (pistes 1 et 2 du complément 2)

Le simulateur connaît les ambiguïtés vraies. Sur les 99 passages du banc final, chaque
entier du réseau (voie large et voie étroite, par liaison et par satellite, à chaque époque
notée) est comparé à la vérité :

| Scénario | Contrôles | Cœur de référence : voie étroite fausse | dont servie (fermée) | Cœur VBS+ : voie étroite fausse | dont servie |
|---|---:|---:|---:|---:|---:|
| `calme` | 3 454 475 | 0 | 0 | 0 | 0 |
| `agitee` | 3 454 475 | 0 | 0 | 0 | 0 |
| `gradient` | 3 454 475 | 0 | 0 | 0 | 0 |
| `base-saute` | 2 997 050 | 393 728 | 354 148 | 0 | 0 |
| `derive` | 3 029 273 | 2 992 | 0 | 0 | 0 |
| `horloge-sat` | 3 454 475 | 0 | 0 | 0 | 0 |
| `multitrajet` | 3 087 656 | 0 | 0 | 0 | 0 |
| `bas` | 2 599 939 | 162 | 0 | 162 | 0 |
| `coupure` | 3 028 592 | 0 | 0 | 0 | 0 |
| `signal-faux` | 3 409 409 | 179 059 | 171 278 | 179 059 | 171 278 |

(`saut-signal` n'est pas comparable : le saut d'un cycle est injecté après le tirage de la
vérité.)

- **Atmosphère** (`calme`, `agitee`, `gradient`), multitrajet, coupure : **aucun entier faux**,
  sur plus de 3 millions de contrôles par scénario. Les fausses fixations à moyenne distance
  (§ 1.3) ne viennent donc pas d'une ambiguïté réseau mal validée.
- Les entiers faux apparaissent quand une **mesure est fausse** : base qui saute, signal qui
  glisse. Pour la base qui saute ou dérive, la veille les supprime tous en amont (la base écartée
  se tait). Pour le signal qui glisse, le réglage livré laisse le signal dans les mesures : le
  cœur VBS+ garde alors les mêmes entiers faux que le cœur de référence ; dans la mesure faite
  avec le retrait de la bande en quarantaine (même banc, 99 passages), il n'en avait **aucun**.
  C'est donc bien ce signal qui fausse les entiers, et la veille sait lequel ; ce qui manque est
  une façon de le neutraliser sans appauvrir le rover (§ 2.5).
- **Piste 1, validation à taux d'échec fixe** (Verhagen et Teunissen 2013) : dans ce banc, il n'y
  a aucun entier faux à écarter par un meilleur seuil quand les mesures sont saines, et un seuil
  de ratio ne répare pas un modèle faux (base déplacée). **Mesurée : sans objet dans ce banc** ;
  à reprendre sur données réelles, où `ge_netrtk` devra exposer sa solution flottante (le module
  n'est pas modifiable dans cette mission).
- **Piste 2, résolution partielle** (Teunissen, Joosten et Tiberius 1999 ; Parkins 2011) :
  `ge_ar` la fait déjà (exclusion des pires ambiguïtés, élévation minimale de 15°, variance
  maximale, taux de succès minimal de 0,999, ratio de 3) et `ge_netrtk` ne sert que les satellites
  fermés sur les trois côtés d'un triangle. Même constat : aucun entier faux à gagner ici.

### 2.7 Biais lisse : d'où viennent les fausses fixations à moyenne distance

**Sonde.** Le banc place, à la position de chaque rover, un récepteur jumeau sans multitrajet. La
double différence de phase entre la station virtuelle et ce jumeau doit tomber sur un entier :
l'écart à l'entier est l'erreur vraie de la correction, satellite par satellite (réseau de 60 km,
graine 2, première fréquence, pire satellite de l'époque) :

| Atmosphère | Rover à 7,5 km | à 25 km | à 34 km |
|---|---|---|---|
| calme : médiane / 95 % | 9,7 / 18,9 mm | 8,6 / 17,5 mm | 8,6 / 17,0 mm |
| agitée : médiane / 95 % | 44,5 / 58,6 mm | plus d'un demi-cycle (9,5 cm) | plus d'un demi-cycle |

Par atmosphère agitée (onde de 0,6 TECU sur 150 km), **l'interpolation plane se trompe de 4 cm à
7,5 km et de plus de 9,5 cm au-delà de 25 km** sur le pire satellite, alors que les entiers du
réseau sont tous justes (§ 2.6). C'est le « biais lisse » du complément C.5.

**Indicateur de courbure** (`vp_champ`) : une surface du second degré est ajustée, satellite par
satellite, sur les sept bases ; son écart à l'interpolation plane, au point du rover, mesure ce
que le plan ne voit pas.

| Atmosphère | Courbure (pire satellite) : médiane / 95 % / maximum |
|---|---|
| calme, rover à 7,5 – 34 km | 2 à 5 mm / 4 à 10 mm / 7 à 20 mm |
| agitée, rover à 7,5 km | 28 / 36 / 51 mm |
| agitée, rover à 25 – 34 km | 51 à 57 / 66 à 73 / 99 à 106 mm |

Autour de **2 cm**, l'indicateur sépare presque entièrement les deux situations : par temps calme
il ne dépasse jamais 2 cm ; par atmosphère agitée il est au-dessus de 2 cm 94 % du temps à 7,5 km
(3 367 époques sur 3 599) et toujours à 25 – 34 km.

**Utilisé comme correction** (surface courbe au lieu du plan, option `--courbure`, un passage) :
l'erreur du pire satellite à 7,5 km passe de 44,5 à 30,1 mm, le taux de fix de 62,1 à 71,4 %, la
première fixation de 173 à 125 s ; au-delà de 25 km l'erreur reste de 7 cm. Par temps calme, il
dégrade un peu (9,7 → 10,4 mm). Gain partiel : sept bases à 60 km ne suffisent pas à décrire une
onde de 150 km.

**État** : l'indicateur et la garde (option `--courbure-seuil`, hystérésis à deux états, repli sur
la base la plus proche) sont écrits et essayés sur un passage, **pas encore mesurés sur le banc
complet ni activés par défaut**. C'est l'entrée de l'étape 3 (modèle spatial, interpolation par
covariance), où la garde sera mesurée contre les 675 fausses fixations du scénario
`agitee`, inchangées dans cette partie.

### 2.8 Tableau final de la partie 1, par scénario

99 passages (11 scénarios × 3 réseaux × 3 graines), réglages livrés. La voie `vbs+` est
la veille suivie des modules actuels.

| Scénario | Voie | Époques | Fixées | Fausses | Fausses / 10 000 | Hors 3σ | 1re fixation | Départs sans fixation | RMS plan / hauteur (mm) | 95 % plan / hauteur (mm) | Bascules | Sans correction (coupures) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| calme | base | 140400 | 74.5 % | 163 | 15.6 | 855 | 10 s | 0 sur 234 | 12.8 / 24.3 | 23 / 50 | 0 | 0 (0) |
| calme | vrs | 140400 | 85.9 % | 0 | 0.0 | 951 | 16 s | 0 sur 234 | 11.3 / 18.8 | 20 / 38 | 0 | 0 (0) |
| calme | vbs | 140400 | 85.8 % | 0 | 0.0 | 1134 | 16 s | 0 sur 234 | 11.4 / 19.4 | 20 / 39 | 15 | 0 (0) |
| calme | vbs+ | 140400 | 85.9 % | 0 | 0.0 | 951 | 16 s | 0 sur 234 | 11.3 / 18.8 | 20 / 38 | 0 | 0 (0) |
| agitee | base | 140400 | 24.7 % | 15 | 4.3 | 408 | > 600 s | 134 sur 234 | 13.0 / 22.3 | 22 / 43 | 0 | 0 (0) |
| agitee | vrs | 140400 | 57.1 % | 675 | 84.3 | 4674 | 112 s | 24 sur 234 | 15.7 / 23.5 | 29 / 48 | 0 | 0 (0) |
| agitee | vbs | 140400 | 57.1 % | 675 | 84.3 | 4674 | 112 s | 24 sur 234 | 15.7 / 23.5 | 29 / 48 | 0 | 0 (0) |
| agitee | vbs+ | 140400 | 57.1 % | 675 | 84.3 | 4674 | 112 s | 24 sur 234 | 15.7 / 23.5 | 29 / 48 | 0 | 0 (0) |
| gradient | base | 140400 | 52.1 % | 157 | 21.5 | 663 | 12 s | 24 sur 234 | 12.2 / 23.5 | 22 / 49 | 0 | 0 (0) |
| gradient | vrs | 140400 | 83.3 % | 4 | 0.3 | 865 | 18 s | 0 sur 234 | 11.4 / 19.0 | 20 / 38 | 0 | 0 (0) |
| gradient | vbs | 140400 | 83.2 % | 4 | 0.3 | 865 | 18 s | 0 sur 234 | 11.4 / 19.0 | 20 / 38 | 2 | 0 (0) |
| gradient | vbs+ | 140400 | 83.3 % | 4 | 0.3 | 865 | 18 s | 0 sur 234 | 11.4 / 19.0 | 20 / 38 | 0 | 0 (0) |
| base-saute | base | 140400 | 74.5 % | 74121 | 7083.4 | 74679 | 10 s | 0 sur 234 | 108.4 / 98.3 | 141 / 146 | 0 | 0 (0) |
| base-saute | vrs | 140400 | 62.3 % | 47159 | 5395.1 | 48266 | 20 s | 20 sur 234 | 94.6 / 86.8 | 139 / 148 | 78 | 104 (52) |
| base-saute | vbs | 140400 | 61.8 % | 46774 | 5389.3 | 48057 | 19 s | 20 sur 234 | 94.6 / 87.0 | 139 / 147 | 93 | 0 (0) |
| base-saute | vbs+ | 140400 | 56.2 % | 66 | 8.4 | 1042 | 15 s | 13 sur 234 | 12.3 / 23.9 | 21 / 52 | 0 | 78 (39) |
| derive | base | 140400 | 74.5 % | 59928 | 5727.8 | 77791 | 10 s | 0 sur 234 | 50.7 / 24.2 | 73 / 50 | 0 | 0 (0) |
| derive | vrs | 140400 | 75.8 % | 50597 | 4755.0 | 64733 | 16 s | 0 sur 234 | 46.2 / 20.0 | 72 / 41 | 47 | 86 (43) |
| derive | vbs | 140400 | 75.7 % | 50626 | 4765.2 | 64882 | 16 s | 0 sur 234 | 46.2 / 20.5 | 72 / 42 | 60 | 0 (0) |
| derive | vbs+ | 140400 | 56.4 % | 66 | 8.3 | 3779 | 18 s | 12 sur 234 | 13.9 / 24.0 | 24 / 52 | 39 | 78 (39) |
| horloge-sat | base | 140400 | 74.5 % | 163 | 15.6 | 855 | 10 s | 0 sur 234 | 12.8 / 24.3 | 23 / 50 | 0 | 0 (0) |
| horloge-sat | vrs | 140400 | 85.9 % | 0 | 0.0 | 951 | 16 s | 0 sur 234 | 11.3 / 18.8 | 20 / 38 | 0 | 0 (0) |
| horloge-sat | vbs | 140400 | 85.8 % | 0 | 0.0 | 1134 | 16 s | 0 sur 234 | 11.4 / 19.4 | 20 / 39 | 15 | 0 (0) |
| horloge-sat | vbs+ | 140400 | 85.9 % | 0 | 0.0 | 951 | 16 s | 0 sur 234 | 11.3 / 18.8 | 20 / 38 | 0 | 0 (0) |
| multitrajet | base | 140400 | 43.9 % | 623 | 101.1 | 10040 | 12 s | 4 sur 234 | 21.4 / 36.6 | 38 / 74 | 0 | 0 (0) |
| multitrajet | vrs | 140400 | 58.6 % | 319 | 38.7 | 2873 | 24 s | 0 sur 234 | 15.8 / 32.8 | 28 / 65 | 94 | 60 (30) |
| multitrajet | vbs | 140400 | 58.4 % | 353 | 43.0 | 3097 | 24 s | 0 sur 234 | 15.8 / 33.1 | 28 / 66 | 111 | 0 (0) |
| multitrajet | vbs+ | 140400 | 59.7 % | 310 | 37.0 | 2787 | 24 s | 0 sur 234 | 15.6 / 32.5 | 28 / 65 | 89 | 50 (25) |
| bas | base | 140400 | 46.9 % | 430 | 65.3 | 4071 | 10 s | 2 sur 234 | 17.6 / 35.3 | 32 / 73 | 0 | 0 (0) |
| bas | vrs | 140400 | 89.9 % | 14 | 1.1 | 1896 | 12 s | 0 sur 234 | 12.8 / 28.3 | 24 / 53 | 0 | 0 (0) |
| bas | vbs | 140400 | 89.7 % | 11 | 0.9 | 1893 | 12 s | 0 sur 234 | 12.9 / 28.2 | 24 / 54 | 9 | 0 (0) |
| bas | vbs+ | 140400 | 89.9 % | 14 | 1.1 | 1896 | 12 s | 0 sur 234 | 12.8 / 28.3 | 24 / 53 | 0 | 0 (0) |
| coupure | base | 140400 | 64.3 % | 163 | 18.1 | 857 | 10 s | 0 sur 234 | 13.0 / 24.2 | 23 / 50 | 0 | 12870 (78) |
| coupure | vrs | 140400 | 70.7 % | 1 | 0.1 | 957 | 14 s | 0 sur 234 | 12.2 / 19.6 | 22 / 40 | 156 | 12870 (78) |
| coupure | vbs | 140400 | 72.6 % | 1 | 0.1 | 1140 | 13 s | 0 sur 234 | 12.2 / 20.7 | 22 / 43 | 204 | 0 (0) |
| coupure | vbs+ | 140400 | 71.0 % | 1 | 0.1 | 1055 | 12 s | 0 sur 234 | 12.7 / 23.6 | 23 / 49 | 234 | 156 (78) |
| saut-signal | base | 140400 | 74.2 % | 184 | 17.7 | 893 | 10 s | 0 sur 234 | 12.8 / 24.4 | 23 / 51 | 0 | 0 (0) |
| saut-signal | vrs | 140400 | 83.0 % | 99 | 8.5 | 1128 | 23 s | 0 sur 234 | 11.9 / 21.7 | 21 / 41 | 0 | 0 (0) |
| saut-signal | vbs | 140400 | 82.6 % | 99 | 8.5 | 1433 | 23 s | 0 sur 234 | 12.0 / 22.4 | 21 / 43 | 15 | 0 (0) |
| saut-signal | vbs+ | 140400 | 83.0 % | 99 | 8.5 | 1128 | 23 s | 0 sur 234 | 11.9 / 21.7 | 21 / 41 | 0 | 0 (0) |
| signal-faux | base | 140400 | 33.1 % | 1808 | 389.5 | 4093 | 22 s | 26 sur 234 | 14.1 / 39.5 | 26 / 93 | 0 | 0 (0) |
| signal-faux | vrs | 140400 | 52.1 % | 216 | 29.6 | 2267 | 27 s | 20 sur 234 | 12.3 / 23.1 | 21 / 48 | 0 | 0 (0) |
| signal-faux | vbs | 140400 | 51.7 % | 216 | 29.8 | 2529 | 27 s | 20 sur 234 | 12.3 / 24.0 | 21 / 51 | 15 | 0 (0) |
| signal-faux | vbs+ | 140400 | 52.1 % | 216 | 29.6 | 2267 | 27 s | 20 sur 234 | 12.3 / 23.1 | 21 / 48 | 0 | 0 (0) |

Bases écartées par la veille, sauts marqués et quarantaines, par scénario (9 passages chacun) :

| Scénario | Base centrale écartée | Autres bases écartées | Sauts marqués | Quarantaines annoncées |
|---|---:|---:|---:|---:|
| `calme` | 0 | 0 | 0 | 0 |
| `agitee` | 0 | 0 | 0 | 0 |
| `gradient` | 0 | 0 | 0 | 0 |
| `base-saute` | 9 | 0 | 0 | 0 |
| `derive` | 9 | 0 | 0 | 0 |
| `horloge-sat` | 0 | 0 | 0 | 0 |
| `multitrajet` | 0 | 0 | 0 | 366 |
| `bas` | 0 | 0 | 2 | 1559 |
| `coupure` | 0 | 0 | 0 | 0 |
| `saut-signal` | 0 | 0 | 36 | 0 |
| `signal-faux` | 0 | 0 | 0 | 20 |

Lecture :

- `base-saute`, `derive` : le gain de cette partie.
- `calme`, `agitee`, `gradient`, `horloge-sat`, `saut-signal`, `signal-faux`, `bas` : la voie
  `vbs+` fait comme la voie `vrs` (aucune base écartée, quarantaines annoncées seulement).
- `coupure` : la voie `vbs+` se replie sur une base qui parle au lieu de la base muette ; les
  époques sans correction tombent de 12 870 à 156.
- `multitrajet` : la base au fort multitrajet n'est pas écartée (elle n'a pas bougé) ; ses
  signaux les plus biaisés sont annoncés.

### 2.9 Seuils, et d'où ils viennent

| Seuil | Valeur | Mesure qui le justifie |
|---|---|---|
| base écartée, en plan | 25 mm | sans panne : 19 mm au plus (§ 2.4) ; dérive vue avant 5 cm jusqu'à 6 mm/min |
| base écartée, en hauteur | 45 mm | sans panne : 32 mm au plus ; la hauteur flotte davantage (troposphère), surtout à 95 km |
| marche aléatoire du déplacement | 10⁻⁹ m²/s | dispersion sans panne et retard devant une dérive de 3 mm/min : 10⁻⁸ : 19/47 mm et 3,1 cm ; **10⁻⁹ : 15/27 mm et 3,3 cm** ; 10⁻¹⁰ : 13/20 mm et 4,5 cm |
| saut d'un signal entre deux époques | 4 cm, élargi sous 30° | aucun saut inventé sans panne ; avant l'élargissement : 1 878 fausses alertes par passage |
| pas d'antenne en une époque | 2 cm et 6 fois son incertitude | en dessous, le bruit d'une époque, ajouté de temps en temps, faisait errer la hauteur estimée de 4 cm et plus |
| déplacement commun lu dans les résidus | 2 cm en plan, 6 fois son incertitude, 3 époques de suite | sans panne : jusqu'à 6,0 fois l'incertitude en une époque (8,8 sous fort multitrajet), d'où les trois époques exigées |
| test local d'une mesure | 5 écarts-types et 5 cm | sans panne : 4,5 écarts-types au plus sur un passage calme ; les 5 cm ne sont pas balayés finement (en dessous, le multitrajet ordinaire d'un satellite bas, 2 à 5 cm sur la combinaison, entre en quarantaine) |
| innovations cumulées | dérive tolérée 1,5 écart-type, alarme à 30 | biais de 0,3 à 0,5 mm/s vu à 2,0 – 2,7 cm |
| sortie de quarantaine | 600 s stables | la plus longue période du multitrajet simulé (10 minutes) ; non balayé |
| retour d'une base écartée | 1 800 s sous la moitié des seuils | repris de `ge_bases` ; non mesuré (aucun retour dans le banc) |
| masque de la veille | 10° | celui du cœur réseau ; 15° ne change pas la dispersion |
| garde de courbure (voie VBS+) | 8 cm sur le pire satellite, sortie à 4 cm | § 2.11 b : 3 et 5 cm coupent le service là où il n'y avait aucune fausse fixation (agitée, 60 km : 31 et 34 % fixé au lieu de 70 %) ; 12 cm laisse passer 466 fausses fixations ; 8 cm : 675 → 6 |
| garde du témoin | réglages de `gv_temoin` : 3 fixations fausses sur 10, ou biais de 3 cm en plan / 5 cm en hauteur sur 20 époques ; retour après 30 min | repris du module porté, non remesurés ; aucun retrait à tort par temps calme sur 27 passages (§ 2.11 c) |

**Mesuré, non retenu** :

- *Anticipation du retard par la vitesse* (déplacement estimé plus vitesse × 120 s) : elle ramène
  la détection des dérives de 12 à 180 mm/min entre 4,0 et 4,6 cm, mais sans aucune panne elle
  monte à 55 mm sous fort multitrajet sur le réseau de 95 km, et a écarté deux bases immobiles
  dans un passage sur 99. Gardée comme réglage, éteinte.
- *Rattrapage lissé du déplacement commun* (deux essais) : dispersion sans panne portée de 18/34 à
  25/61 mm, une base immobile écartée. Remplacé par le test strict « 6 fois l'incertitude, 3
  époques ».
- *Retrait des signaux en quarantaine* : § 2.5.
- *Masque de la veille à 15°* : aucun gain sur la dispersion.
- *Hauteur plus libre dans le filtre* (`q_haut_m2_s`), *variation de l'écart troposphérique d'une
  base* (`base_zwd_m`), et deux lectures de la hauteur retirées du code : § 2.11 a.
- *Surface courbe à la place du plan* (`--courbure`) : § 2.11 b.
- *Garde du témoin avec repli sur la base la plus proche* : § 2.11 c.

### 2.10 Reste à faire de l'étape 2

| Sujet | État |
|---|---|
| Dérives rapides (12 à 600 mm/min) vues vers 5 à 6 cm | limite connue ; piste : un second filtre plus rapide, ou un test cumulatif sur le déplacement commun |
| Dérive ou saut **en hauteur** seule | **mesuré (§ 2.11 a)** : saut vu à la seconde dès 5,3 cm ; dérive lente en hauteur vue trop tard (12 à 87 cm) : limite, quatre remèdes mesurés et non retenus |
| Garde de courbure sur le banc complet (biais lisse, `agitee`) | **mesurée et retenue à 8 cm (§ 2.11 b)** : 679 fausses fixations → 10 sur les passages d'atmosphère ; surface courbe à la place du plan : mesurée, non retenue |
| Garde du témoin (complément C.4) | **mesurée (§ 2.11 c)** : « zone coupée » gagne sans fausse fixation de plus (1 451 → 779) ; « repli sur la base la plus proche » non retenu ; option du banc, pas un réglage par défaut |
| Test de fermeture des triangles en mètres (complément C.1) | non fait ; les entiers du cœur sont tous justes dans le banc, la fermeture en mètres n'y apporterait rien de mesurable sans données réelles |
| Filtrage sidéral du multitrajet (piste 3) | non fait : il faut d'abord un multitrajet simulé qui dépend de la direction du satellite, et un second jour simulé. Le filtre de la veille voit déjà le saut de 17 cm et la dérive de 3 mm/min **malgré** le multitrajet ; le filtrage sidéral servirait à abaisser les seuils (25 et 45 mm) |
| Réparer un signal en quarantaine au lieu de le retirer | piste ouverte par le § 2.5 |
| Différence temporelle à 30 s | bruit de 1 à 3 cm par époque ; piste : ajouter au modèle la variation de la troposphère (erreur zénithale × variation de la fonction de projection) |
| Troisième régime, au-delà de 50 km (septième piste) | **mesuré (§ 6)** : code seul au-delà de 50 km d'une base seule, plan des bases dans les trous et au bord sous contrôles ; plan sans limite de distance : non retenu (un site réel) ; septième piste proprement dite : **mesurée (§ 7)** |
| Mesures propres par signal dans le fichier d'état (contrat 22) | **fait (§ 8.6)** : rejets par (base, satellite, bande), sauts marqués, bases écartées, dans les champs `vbs_plus` ajoutés |
| Données réelles | attendues dans `donnees-reelles/` |

### 2.11 Étape 2, partie 2 : hauteur seule, garde de courbure, garde du témoin

Mesuré le 21/11/2026, toujours en simulation. Trois sujets du « reste à faire » (§ 2.10).

#### a) Base qui saute ou qui dérive dans une seule direction

Le saut et la dérive des scénarios mêlaient les trois directions (ou seulement l'est). Ici, la même
longueur est mise sur un seul axe (`--direction est|nord|haut`) : 297 passages de surveillance
seule (3 réseaux × 3 graines par case), aucune base immobile écartée dans aucun.

| Saut de la base | vers l'est | vers le nord | vers le haut |
|---|---|---|---|
| 1,8 cm | pas écartée (sous le seuil) | pas écartée | pas écartée |
| 2,6 cm | écartée 9/9 (28 s en médiane, 97 s au plus) | écartée 9/9 à la seconde | pas écartée (seuil en hauteur : 4,5 cm) |
| 3,5 cm | écartée 9/9 à la seconde | 9/9 à la seconde | pas écartée ; pas vu 9/9 par la différence temporelle |
| 5,3 cm | 9/9 à la seconde | 9/9 à la seconde | **écartée 9/9** (à la seconde, 14 s au plus) |
| 8,8 et 17,6 cm | 9/9 à la seconde | 9/9 à la seconde | 9/9 à la seconde |

Un saut en hauteur de moins de 4,5 cm laisse la base en service : c'est voulu, le rover n'est
compté faux en hauteur qu'au-delà de 10 cm.

| Dérive de la base | vers l'est | vers le nord | vers le haut |
|---|---|---|---|
| 1,5 mm/min (3 cm en tout) | écartée à 2,9 cm | à 2,8 cm | pas écartée (3 cm en tout) |
| 3 mm/min (6 cm en tout) | à 3,4 cm | à 3,1 cm | pas écartée (6 cm en tout) |
| 6 mm/min (12 cm) | à 4,0 cm | à 4,2 cm | **à 12 cm seulement** (à la fin de la dérive) |
| 12 mm/min (24 cm) | à 5,0 cm | à 5,2 cm | **à 22 cm** |
| 60 mm/min (1,2 m) | à 4,6 cm | à 5,3 cm | **à 87 cm** (médiane ; 1,2 m au pire) |

**Défaut trouvé : une antenne qui monte ou descend lentement n'est pas vue à temps.** La cause est
physique : sur une époque, un déplacement vertical ressemble à une erreur de troposphère (les deux
dépendent seulement de la hauteur du satellite dans le ciel). Le filtre de chaque liaison range
donc la dérive dans son écart troposphérique et dans ses ambiguïtés flottantes ; sa hauteur
estimée ne vaut que 2,5 cm quand l'antenne a bougé de 70 cm, et des signaux partent en quarantaine
pour « biais lent ».

Quatre remèdes mesurés, **aucun retenu** (chacun reste dans le code, éteint, ou est décrit ici) :

| Remède essayé | Bruit sans panne | Effet sur la dérive verticale | Verdict |
|---|---|---|---|
| Hauteur lue dans les résidus prédits du filtre, avec la troposphère en inconnue (cinq inconnues), lissée | 54 mm (lissage 30 s), 50 mm (120 s), 27 mm (300 s) | — | bruit plus grand que ce qu'on cherche ; non retenu, retiré du code |
| La même sans la troposphère (quatre inconnues), seuil 3 cm, lissage 120 s | 31 mm (30 s), 14 mm (120 s), 7 mm (300 s) | 60 mm/min : 87 → 13 cm ; 6 et 12 mm/min : inchangé (12 et 22 cm) | le filtre absorbe la dérive avant que les résidus ne la montrent ; non retenu, retiré |
| Hauteur par différence à une époque de référence (ambiguïtés annulées), cumulée | 10 à 17 cm brut ; 2,5 à 8,6 cm lissé sur 30 s | — | le multitrajet de l'époque de référence domine ; non retenu, retiré |
| Hauteur plus libre dans le filtre (`q_haut_m2_s`) | hauteur estimée sans panne : 32 mm au plus aujourd'hui ; **63 mm** à 3·10⁻⁸ ; **100 mm** à 10⁻⁷ | à 10⁻⁷ : 12 mm/min vue à 5,1 cm, 60 mm/min à 9,1 cm, mais 7 bases immobiles écartées sur 6 passages au seuil actuel | il faudrait un seuil de plus de 10 cm : sans intérêt ; réglage gardé, éteint |
| Variation de l'écart troposphérique d'une base, sur toutes ses liaisons (`base_zwd_m`) | 28 mm par temps calme, 39 mm avec des satellites bas, 84 mm sur une base au fort multitrajet | 12 mm/min (24 cm) : 27 à 35 mm, comme le bruit ; 60 mm/min : 10 à 18 cm | ne sépare que la dérive la plus rapide ; réglage gardé, éteint |

Conclusion honnête : **avec des ambiguïtés flottantes et du multitrajet, une dérive lente en
hauteur seule ne se sépare pas de la troposphère à mieux que 6 à 10 cm dans ce banc.** Le saut
vertical, lui, est vu à la seconde. **La station témoin, elle, voit cette dérive** (mesuré au c :
1 007 fausses fixations → 1). Autres pistes : l'ajustement quotidien des coordonnées (C-4), et un ajustement du
réseau à ambiguïtés fixées avec la troposphère contrainte. Essai qui garde la limite sous les
yeux : `un_saut_en_hauteur_seule_est_vu_une_derive_en_hauteur_ne_l_est_pas_a_temps`.

#### b) Biais lisse à moyenne distance : surface courbe et garde de courbure

Rappel (§ 2.7) : à moyenne distance, l'erreur vient de l'interpolation **plane** entre trois bases
quand le champ ionosphérique est courbe. `vp_champ` ajuste une surface du second degré sur les sept
bases et mesure son écart au plan, au point du rover, satellite par satellite.

Deux usages, mesurés sur les 27 passages d'atmosphère (`calme`, `agitee`, `gradient`), voie VBS+,
époques fixées et fausses fixations :

| Scénario, réseau | Référence (plan) | Surface courbe à la place du plan | Garde à 3 cm | Garde à 5 cm | **Garde à 8 cm** | Garde à 12 cm |
|---|---|---|---|---|---|---|
| calme, 30 / 60 / 95 km | 85 / 87 / 85 % ; 0 | 85 / 87 / 85 % ; 0 | inchangé | inchangé | inchangé | — |
| agitée, 30 km | 84,4 % ; 0 | 84,9 % ; 0 | 76,6 % ; 0 | 84,4 % ; 0 | 84,4 % ; 0 | 84,4 % ; 0 |
| agitée, 60 km | 70,4 % ; 0 | 77,3 % ; 0 | 30,7 % ; 0 | 33,8 % ; 0 | **61,6 % ; 0** | 70,4 % ; 0 |
| agitée, 95 km | 13,1 % ; **675** | 10,7 % ; 547 | 0,2 % ; 11 | 0,2 % ; 11 | **0,2 % ; 6** | 7,3 % ; 466 |
| gradient, 95 km | 77,2 % ; 4 | 77,5 % ; 0 | 54,3 % ; 23 | 77,2 % ; 4 | 77,2 % ; 4 | — |

Par tranche de distance (les trois scénarios additionnés) :

| Tranche | Référence | Surface courbe | Garde à 5 cm | **Garde à 8 cm** |
|---|---|---|---|---|
| 0–5 km | 82,4 % ; 0 | 82,4 % ; 0 | 82,4 % ; 0 | 82,4 % ; 0 |
| 5–10 km | 86,2 % ; 0 | 86,4 % ; 0 | 86,0 % ; 0 | 86,2 % ; 0 |
| 10–15 km | 86,6 % ; 0 | 87,1 % ; 0 | 86,6 % ; 0 | 86,6 % ; 0 |
| 15–20 km | 80,2 % ; 0 | 82,9 % ; 0 | 70,6 % ; 0 | 79,2 % ; 0 |
| 20–30 km | 66,9 % ; 111 | 69,6 % ; **160** | 55,6 % ; 5 | **60,0 % ; 0** |
| 30–40 km | 74,0 % ; 177 | 74,1 % ; 156 | 60,1 % ; 6 | **70,1 % ; 6** |
| 40–50 km | 59,2 % ; 266 | 58,4 % ; 196 | 55,3 % ; 0 | **55,3 % ; 0** |
| > 50 km | 55,3 % ; 125 | 52,7 % ; 35 | 51,1 % ; 4 | **51,1 % ; 4** |
| **Total** | **679** | 547 | 15 | **10** |

- **Surface courbe à la place du plan : mesurée, non retenue.** Elle gagne au total (679 → 547)
  et en taux de fix (agitée, 60 km : 70 → 77 %), mais la tranche 20–30 km a **49 fausses
  fixations de plus** : la règle de la mission l'écarte. Sept bases ne suffisent pas à bien poser
  une surface à six paramètres par satellite.
- **Garde de courbure : retenue, à 8 cm.** Quand le champ est trop courbe pour le plan, la station
  virtuelle n'est plus servie et le rover repasse sur la base la plus proche (mode dégradé annoncé).
  **679 fausses fixations → 10, aucune tranche ni aucun scénario n'en a davantage.** Les 10 qui
  restent sont celles de la base seule ou d'époques sous le seuil.
- **Le prix est la disponibilité, et il est assumé** : par atmosphère agitée sur le réseau de
  95 km, le service ne fixe plus (13 % → 0,2 %) ; mais là, une fixation sur huit était fausse. Sur le
  réseau de 60 km, 70 % → 62 % d'époques fixées. Par temps calme et sur le réseau de 30 km, rien
  ne change. C'est le « droit de ne pas servir » de la septième piste, appliqué dès 20 km.
- **Seuil mesuré** : 3 et 5 cm coupent trop (agitée, 60 km : 31 et 34 % au lieu de 70 %, alors qu'il
  n'y avait aucune fausse fixation à éviter) ; 12 cm laisse passer 466 fausses fixations ; 8 cm est
  le plus large qui les arrête. Sortie du mode dégradé à la moitié du seuil (4 cm). À remesurer sur
  données réelles : l'ionosphère simulée « agitée » fixe ce chiffre.

La garde est maintenant **le réglage par défaut de la voie VBS+** (`VP_COURBURE_SEUIL_M`,
`--courbure-seuil 0` pour l'éteindre). La garde éteinte, la voie VBS+ rend exactement les
résultats de la partie 1 (vérifié fichier contre fichier sur deux passages).

**Deux défauts de la garde, trouvés en la rejouant sur tout le banc et sur les sites réels, et
corrigés :**

1. *Un signal faux pris pour de la courbure.* Dans le scénario `signal-faux`, le satellite dont un
   signal glisse sur une base a l'air d'un champ courbe ; la garde renvoyait le rover sur la base
   la plus proche, c'est-à-dire la base fautive : **11 fausses fixations de plus** (216 → 227).
   Correction : un satellite dont la veille tient un signal en quarantaine ne compte plus dans la
   mesure de courbure. Résultat : 216, comme avant. Essai :
   `la_garde_de_courbure_ne_prend_pas_un_signal_faux_pour_de_la_courbure`.
2. *Une géométrie de bases qui amplifie le bruit.* L'écart « surface moins plan » est une somme
   pondérée des valeurs des bases ; ses poids ne dépendent que de la géométrie. Sur le réseau
   régulier du banc, un bruit de 1 cm par base donne 0,05 à 0,4 cm sur l'écart. Au centre dense des
   stations officielles (sept bases mal réparties), il en donne **28** : par temps calme, la garde
   voyait une courbure qui n'existe pas (80 % → 75 % d'époques fixées au centre dense, 83 % → 36 %
   au trou de 42 km, sans aucune fausse fixation à éviter). Correction : au-delà d'un gain de 1,
   la garde passe à une surface plus simple (plan plus une courbure égale dans toutes les
   directions, quatre inconnues) ; si celle-ci amplifie encore trop, la courbure n'est pas
   mesurable pour ce satellite et la garde ne se prononce pas. Les résultats du réseau régulier
   ne changent pas (gain de 0,4 au plus). Essai :
   `la_garde_de_courbure_ne_se_declenche_pas_sur_une_geometrie_qui_amplifie_le_bruit`. Sites réels
   rejoués : § 3.3.

#### c) Garde du témoin (complément C.4)

Une **station témoin** est une base réelle laissée hors du réseau : elle reçoit la station
virtuelle comme un rover, calcule sa position et la compare à sa position connue. La garde existe
déjà dans les modules portés (`gv_temoin`) ; elle est utilisée telle quelle, avec ses réglages
(zone retirée après 3 fixations fausses sur les 10 dernières, ou un biais moyen de plus de 3 cm en
plan ou 5 cm en hauteur sur 20 époques fixées ; retour après 30 minutes sans écart).

Dans le banc (`--temoin KM`) : la station témoin est dans le même triangle que les rovers, à la
moitié du côté du réseau (15, 30 et 47 km de la base centrale), à 50° alors que les rovers sont à
30° : elle est à 6 à 28 km d'eux. C'est une base (toutes ses fréquences, multitrajet d'une base).
Elle ne change rien aux tirages des autres récepteurs : garde éteinte, les 99 passages rendent les
mêmes fichiers que sans elle (vérifié sur un passage, et par un essai).

Les 99 passages, voie VBS+ (1 544 400 époques-rover), **sans la garde de courbure** (les deux
gardes sont mesurées séparément ; « sans témoin » est la partie 1) :

| | Sans témoin | Témoin, **repli** sur la base la plus proche | Témoin, **zone coupée** (plus de correction) |
|---|---:|---:|---:|
| Fausses fixations, total | 1 451 | 911 | **779** |
| dont `agitee`, 95 km | 675 | 50 | 39 |
| dont `multitrajet`, 60 km | 102 | **134** | 68 |
| dont `multitrajet`, 95 km | 134 | **187** | 132 |
| Passages qui ont plus de fausses fixations qu'avant | — | **2** | **0** |
| Époques-rover sans correction | 362 | 440 | 62 879 (4,1 %) |
| Passages où la zone est retirée | — | 10 sur 99 | 10 sur 99 |

Par tranche :

| Tranche | Sans témoin | Repli | Zone coupée |
|---|---|---|---|
| 0–5 km | 72,5 % ; 164 | 72,2 % ; 164 | 71,7 % ; 164 |
| 5–10 km | 76,3 % ; 132 | 75,9 % ; 105 | 75,3 % ; 98 |
| 10–15 km | 78,4 % ; 19 | 78,3 % ; 19 | 78,3 % ; 19 |
| 15–20 km | 74,1 % ; 105 | 73,7 % ; 105 | 73,1 % ; 105 |
| 20–30 km | 64,9 % ; 243 | 63,5 % ; 171 | 62,8 % ; 130 |
| 30–40 km | 73,0 % ; 232 | 71,7 % ; 146 | 70,9 % ; 63 |
| 40–50 km | 61,7 % ; 370 | 60,6 % ; 135 | 60,5 % ; 135 |
| > 50 km | 60,7 % ; 186 | 59,1 % ; 66 | 58,9 % ; 65 |

- **La station témoin ne se trompe presque jamais seule** : 268 319 époques fixées, 19 fausses.
  Elle retire sa zone dans 10 passages : les trois `agitee` à 95 km, cinq `multitrajet`, deux
  `signal-faux`. Aucun retrait par temps calme.
- **« Repli sur la base la plus proche » : mesuré, non retenu.** Il gagne au total, mais dans le
  scénario `multitrajet` la base la plus proche est justement la base au fort multitrajet : 107
  fausses fixations de plus dans deux passages (5 → 59 et 36 → 89).
- **« Zone coupée » : gain sans aucune fausse fixation de plus** (1 451 → 779, aucun passage ne
  fait pire). Le prix : 4,1 % des époques sans correction, dans les 10 passages où la zone tombe,
  parce que le retour demande 30 minutes sans écart.
- **Les seuils sont ceux du module porté**, non remesurés : ils n'ont déclenché aucun retrait à
  tort par temps calme. Sur les dix retraits, sept viennent du biais en hauteur (5 cm), un du
  biais en plan (3 cm), deux de trois fixations fausses sur dix. À remesurer sur données réelles.
- **Limite de ce résultat** : il faut une station témoin dans la zone. Sur un réseau réel, c'est
  une base qu'on retire du maillage ; elle ne protège que son voisinage. Avec la garde de courbure
  (b), qui ne demande aucune station, la station témoin n'apporte presque plus rien sur l'atmosphère
  (675 → 6 sans elle) ; il lui reste le multitrajet et les signaux faux d'une base.
- La garde du témoin reste donc une **option** du banc (`--temoin KM --temoin-coupe`), pas un
  réglage par défaut.

**La station témoin voit la dérive verticale que la veille ne voit pas** (défaut du a). Base
centrale qui monte de 12 mm/min à partir de 600 s (24 cm en tout), trois passages (un par réseau,
une graine), fausses fixations :

| Réseau | VRS actuel | VBS+ sans témoin | VBS+ avec témoin, zone coupée | La zone tombe à | La veille écarte la base à |
|---|---:|---:|---:|---:|---:|
| 30 km | 6 025 | 1 007 | **1** | 1 123 s | 1 730 s |
| 60 km | 8 251 | 1 450 | **75** | 1 119 s | 1 725 s |
| 95 km | 5 386 | 673 | **6** | 1 086 s | 1 714 s |

La station témoin lit un biais de 5 cm sur sa propre hauteur quand la base a bougé d'environ
10 cm, dix minutes avant la veille. C'est aujourd'hui le seul contrôle du banc qui arrête une
dérive verticale lente ; il ne dit pas quelle base est en cause, d'où la zone coupée entière.

### 2.12 Tableau final de la partie 2

Les 99 passages rejoués avec les réglages livrés de la partie 2 (veille inchangée, garde de
courbure à 8 cm, sans station témoin). Époques fixées ; fausses fixations.

| Scénario | VRS actuel | VBS actuel | VBS+ partie 1 | **VBS+ partie 2** |
|---|---|---|---|---|
| `calme` | 85,9 % ; 0 | 85,8 % ; 0 | 85,9 % ; 0 | **85,9 % ; 0** |
| `agitee` | 57,1 % ; 675 | 57,1 % ; 675 | 57,1 % ; 675 | **49,7 % ; 6** |
| `gradient` | 83,3 % ; 4 | 83,2 % ; 4 | 83,3 % ; 4 | **83,3 % ; 4** |
| `base-saute` | 62,3 % ; 47159 | 61,8 % ; 46774 | 56,2 % ; 66 | **56,2 % ; 66** |
| `derive` | 75,8 % ; 50597 | 75,7 % ; 50626 | 56,4 % ; 66 | **56,4 % ; 66** |
| `horloge-sat` | 85,9 % ; 0 | 85,8 % ; 0 | 85,9 % ; 0 | **85,9 % ; 0** |
| `multitrajet` | 58,6 % ; 319 | 58,4 % ; 353 | 59,7 % ; 310 | **59,7 % ; 310** |
| `bas` | 89,9 % ; 14 | 89,7 % ; 11 | 89,9 % ; 14 | **89,9 % ; 14** |
| `coupure` | 70,7 % ; 1 | 72,6 % ; 1 | 71,0 % ; 1 | **71,0 % ; 1** |
| `saut-signal` | 83,0 % ; 99 | 82,6 % ; 99 | 83,0 % ; 99 | **83,0 % ; 99** |
| `signal-faux` | 52,1 % ; 216 | 51,7 % ; 216 | 52,1 % ; 216 | **52,1 % ; 216** |
| **Total des fausses fixations** | 99084 | 98759 | 1451 | **782** |

| Tranche | VRS actuel | VBS actuel | VBS+ partie 1 | **VBS+ partie 2** |
|---|---|---|---|---|
| 0–5 km | 74,3 % ; 19651 | 74,2 % ; 19764 | 72,5 % ; 164 | **72,5 % ; 164** |
| 5–10 km | 79,1 % ; 20864 | 79,3 % ; 20955 | 76,3 % ; 132 | **76,3 % ; 132** |
| 10–15 km | 76,1 % ; 7134 | 76,6 % ; 7100 | 78,4 % ; 19 | **78,4 % ; 19** |
| 15–20 km | 75,2 % ; 15077 | 75,5 % ; 14999 | 74,1 % ; 105 | **73,8 % ; 105** |
| 20–30 km | 68,6 % ; 14400 | 68,5 % ; 14123 | 64,9 % ; 243 | **63,0 % ; 132** |
| 30–40 km | 74,8 % ; 12159 | 74,0 % ; 12037 | 73,0 % ; 232 | **71,9 % ; 61** |
| 40–50 km | 65,7 % ; 5541 | 65,8 % ; 5542 | 61,7 % ; 370 | **60,7 % ; 104** |
| > 50 km | 65,2 % ; 4258 | 65,2 % ; 4239 | 60,7 % ; 186 | **59,6 % ; 65** |

- **VBS+ : 1 451 fausses fixations → 782**, contre 99 084 pour le VRS actuel. Aucun scénario,
  aucune tranche et aucun des 99 passages n'en a plus qu'en partie 1.
- Le gain vient de l'atmosphère agitée (675 → 6). Le prix : 57,1 % → 49,7 % d'époques fixées dans
  ce scénario, rien ailleurs ; 4 851 époques-rover en mode dégradé sur 1 544 400 (0,3 %).
- Aucune base immobile écartée.
- Ce qui reste (782) : multitrajet d'une base (310), signal faux annoncé mais non retiré (216,
  § 2.5), saut de cycle d'un signal (99), base qui saute ou dérive avant d'être écartée (132),
  satellites bas (14), atmosphère (10), coupure (1).

## 3. Réseaux réels : où sont vraiment les bases

Mesuré le 21/11/2026. Seule la **géométrie** est réelle (positions des bases) ; les mesures restent
simulées. Code : `c_port/vbs-plus/banc/vp_reseau.c`, commande `vp_banc reseau`.

### 3.1 Sources

| Réseau | Source | Stations | Position |
|---|---|---|---|
| Centipède | sourcetable du caster, lue une fois par le propriétaire le 21/11/2026 (lecture seule, aucun point de montage ouvert). **Jamais dans Git** : copiée dans `c_port/vbs-plus/donnees/`, dossier ignoré | 1 327 flux lus, 4 écartés (sans observations ou sans position), 1 323 gardés, dont 729 sur le territoire | arrondie à 0,01° (environ 1 km) **dès la lecture** |
| Stations permanentes officielles | M³G, Metadata Management and Distribution System for Multiple GNSS Networks, Observatoire royal de Belgique, https://gnss-metadata.eu, doi:10.24414/ROB-GNSS-M3G ; métadonnées sous licence CC BY 4.0 ; fichier `bench/reseaux-reels/stations-m3g.csv` de la branche `travail/donnees-reseaux-reels` | 678 lues, 74 écartées (équipement retiré), 604 gardées, dont 462 sur le territoire | au millième de degré (donnée publique) |

Aucune connexion à crtk.net ni à un autre serveur : les deux fichiers sont lus sur le disque.
Aucun nom ni aucune position de base Centipède n'apparaît dans ce document ni dans Git.

**Territoire** : la France métropolitaine continentale, par un contour approché de 50 sommets
écrit à la main (pas de fond de carte téléchargé) : sans la Corse ni les îles, juste à 10 à 20 km
près. Grille de 0,05° (26 023 cellules). Les parts ci-dessous sont donc justes à quelques points.

### 3.2 Part du territoire selon la distance à la base la plus proche

| | Centipède | Stations officielles (M³G) |
|---|---:|---:|
| à moins de 15 km d'une base (régime « courte distance ») | **58,3 %** | 43,3 % |
| de 15 à 50 km (régime « moyenne distance ») | **41,2 %** | 56,7 % |
| à plus de 50 km | **0,6 %** | 0,0 % |
| distance à la base la plus proche : médiane / 90e centile / maximum | 13,2 / 26,7 / 67,3 km | 16,5 / 27,2 / 45,4 km |
| d'une base à sa voisine la plus proche : médiane / 90e centile / maximum | 12,8 / 24,9 / 41,1 km | 17,0 / 31,1 / 49,4 km |

- **Quatre dixièmes du territoire sont en moyenne distance** sur Centipède, plus de la moitié sur
  le réseau officiel : c'est là que le VRS actuel fait ses fausses fixations (§ 1.3), et c'est la
  cible de l'étape 3.
- **Le « plus de 50 km » est rare** en métropole continentale (0,6 % sur Centipède, des trous
  isolés jusqu'à 67 km) : le troisième régime de la septième piste concerne surtout les bords et
  ces quelques trous.
- La sourcetable liste tous les points de montage déclarés, sans dire lesquels émettent : ces
  parts sont celles du réseau **déclaré**.
- Le README des données officielles donne pour la France 482 stations actives et une voisine la
  plus proche à 17 km en médiane, 31 km au 90e centile, 59 km au plus ; ici 462 stations dans le
  contour (sans la Corse ni l'outre-mer), 17,0 / 31,1 / 49,4 km.

### 3.3 Trois sites types, rejoués

Le banc choisit trois points sur chaque réseau : le **centre dense** (le plus de bases à moins de
30 km), un **bord côtier** (à moins de 10 km de la côte, plus de 180° d'azimut sans base, base la
plus proche à la distance la plus courante) et un **trou** (le point le plus loin de toute base,
entouré). Il prend les sept bases les plus proches de chaque point, à leurs positions réelles, y
pose un rover, et joue trois scénarios (atmosphère calme, agitée, base la plus proche qui saute
de 17 cm) sur trois graines : 54 passages d'une heure.

| Réseau, site | Base la plus proche | Bases à moins de 30 km | Azimut sans base | Les sept bases |
|---|---:|---:|---:|---|
| Centipède, centre dense | 6,2 km | 15 | 35° | de 6 à 21 km |
| Centipède, bord côtier | 12,6 km | 4 | 182° | de 13 à 40 km |
| Centipède, trou | 64,7 km | 0 | 43° | de 65 à 76 km |
| officiel, centre dense | 2,4 km | 11 | 41° | de 2 à 23 km |
| officiel, bord côtier | 16,3 km | 2 | 222° | de 16 à 66 km |
| officiel, trou | 42,2 km | 0 | 47° | de 42 à 65 km |

Époques fixées et fausses fixations (sur 10 800 époques par case) :

| Site | Scénario | Base seule | VRS actuel | VBS actuel | VBS+ |
|---|---|---|---|---|---|
| Centipède, centre | calme | 78,6 % / 0 | 83,9 % / 0 | 83,9 % / 0 | 83,9 % / 0 |
| | agitée | 78,3 % / 0 | 83,8 % / 0 | 83,8 % / 0 | 83,8 % / 0 |
| | base qui saute | 78,6 % / 5 708 | 60,3 % / 3 754 | 60,2 % / 3 744 | **86,0 % / 0** |
| Centipède, bord | calme | 77,1 % / 120 | 77,1 % / 120 | 77,1 % / 120 | 77,1 % / 120 |
| | agitée | 14,3 % / 0 | 14,3 % / 0 | 14,3 % / 0 | 14,3 % / 0 |
| | base qui saute | 77,1 % / 5 746 | 77,1 % / 5 746 | 77,1 % / 5 746 | **84,4 % / 120** |
| Centipède, trou | calme | 16,3 % / 0 | 16,3 % / 0 | 16,3 % / 0 | 16,3 % / 0 |
| | agitée | 0,1 % / 9 | 0,1 % / 9 | 0,1 % / 9 | 0,1 % / 9 |
| | base qui saute | 17,7 % / 799 | 17,7 % / 799 | 16,4 % / 1 168 | **27,9 % / 3** |
| officiel, centre | calme | 79,0 % / 0 | 80,4 % / 0 | 80,4 % / 0 | 80,4 % / 0 |
| | agitée | 78,2 % / 0 | 80,2 % / 0 | 80,2 % / 0 | 80,2 % / 0 |
| | base qui saute | 79,0 % / 5 892 | 77,2 % / 5 857 | 77,1 % / 5 847 | **78,2 % / 0** |
| officiel, bord | calme | 76,7 % / 86 | 76,7 % / 86 | 76,7 % / 86 | 76,7 % / 86 |
| | agitée | 66,9 % / 69 | 66,9 % / 69 | 66,9 % / 69 | 66,9 % / 69 |
| | base qui saute | 77,4 % / 3 901 | 77,4 % / 3 901 | 76,7 % / 5 754 | **84,6 % / 86** |
| officiel, trou | calme | 57,3 % / 103 | 82,6 % / 0 | 82,6 % / 0 | 82,6 % / 0 |
| | agitée | 0,1 % / 0 | 25,6 % / 60 | 25,6 % / 60 | 25,6 % / 60 |
| | base qui saute | 57,2 % / 4 471 | 44,0 % / 1 924 | 44,3 % / 1 950 | **80,3 % / 10** |

Lecture :

- **Centre dense** : rien à reprocher au VRS actuel sans panne (aucune fausse fixation, 80 à
  84 % fixé, même par atmosphère agitée : les bases sont à 6 à 20 km). Quand la base la plus
  proche saute, le VBS+ l'écarte à la seconde et **continue de servir une station virtuelle**
  avec les triangles voisins : 86 % fixé et aucune fausse fixation, contre 3 754. Dans le réseau
  en étoile du banc (§ 2.4) toutes les zones contenaient la base écartée ; sur un vrai réseau
  dense, ce n'est pas le cas.
- **Bord côtier** : le rover est hors de tout triangle. Les trois services font exactement la
  même chose : la base la plus proche, seule. Le VBS+ n'y apporte que la veille (base qui saute :
  5 746 fausses fixations → 120, celles de la base seule). C'est le régime à construire à
  l'étape 3 : aujourd'hui, au bord, il n'y a pas de station virtuelle.
- **Trou de 65 km (Centipède)** : hors de portée ; les liaisons entre bases dépassent les 100 km
  admis par le cœur réseau. 16 % fixé par temps calme, rien par atmosphère agitée. C'est le
  troisième régime de la septième piste.
- **Trou de 42 km (réseau officiel)** : le rover est dans un triangle, le VRS sert : 82,6 % et
  aucune fausse fixation par temps calme, mais **25,6 % et 60 fausses fixations** par atmosphère
  agitée. C'est le cas « moyenne distance » du § 1.3, retrouvé sur une géométrie réelle.
- **Base qui saute, les six sites** : 21 981 fausses fixations avec le VRS actuel, **219** avec
  le VBS+ ; ce qui reste est celui de la base seule sur laquelle le rover se replie.
- Au bord, la base seule fait 86 à 120 fausses fixations par temps calme à 13 – 16 km : c'est le
  rover du banc sur une ligne de 13 à 16 km, sans station virtuelle pour l'aider.
- **Garde de courbure (partie 2, § 2.11 b) sur ces géométries** : les 54 passages ont été rejoués
  avec la garde ; le tableau ci-dessus ne change pas d'un chiffre. Aux deux centres denses, la
  mesure de courbure tient (gain de bruit 0,5 et 0,6 avec la surface à quatre inconnues) et la
  garde ne se déclenche jamais, à raison : il n'y a pas de fausse fixation. **Au trou de 42 km du
  réseau officiel, la courbure n'est pas mesurable** avec les sept bases du banc (gain supérieur
  à 1 pour les deux surfaces) : la garde ne se prononce pas, et les **60 fausses fixations par
  atmosphère agitée restent**. La première version de la garde, qui se prononçait quand même, les
  supprimait (25,6 % → 0,1 % fixé, 0 fausse), mais au prix de 83 % → 36 % par temps calme au même
  endroit et de 80 % → 75 % au centre dense : un verdict tiré du bruit. C'est le sujet de l'étape 3
  (plus de bases dans la surface, krigeage, troisième régime).

### 3.4 bis Stations témoins : combien de zones en auraient une

Demande du propriétaire (21/11) : activer la station témoin partout où le réseau a une base libre.
Une base est comptée **libre** si une autre base, gardée dans le réseau, est à moins d'un certain
rayon : la retirer du maillage ne change presque rien à la couverture. Le choix est glouton (des
bases les plus serrées aux plus espacées ; la voisine qui justifie un témoin reste dans le
réseau). Les **zones** sont les triangles de Delaunay des bases gardées (le maillage du cœur
réseau), dont le centre est sur le territoire et dont aucun côté ne dépasse 100 km. Une base est
**surveillée** si elle est un sommet d'une zone à témoin : sa dérive se lit sur le témoin (§ 2.11 c).
Commande : `vp_banc reseau`.

| Réseau, rayon | Témoins | Zones | Zones avec un témoin | Part du territoire dans une zone à témoin | Bases surveillées | Zones qui ont une base surveillée | Part du territoire dans ces zones | À moins de 15 km d'une base : avant → après |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| Centipède, 2 km | 12 | 1 386 | 11 (0,8 %) | 0,8 % | 31 sur 830 | 132 | 7,8 % | 57,9 → 57,9 % |
| Centipède, **5 km** | **41** | 1 343 | **32 (2,4 %)** | 1,7 % | 92 sur 801 | 352 | **22,9 %** | 57,9 → 57,6 % |
| Centipède, 10 km | 143 | 1 164 | 115 (9,9 %) | 7,7 % | 272 sur 699 | 830 | 62,9 % | 57,9 → 56,2 % |
| officiel, 2 km | 39 | 826 | 26 (3,1 %) | 2,9 % | 66 sur 529 | 256 | 27,7 % | 43,9 → 43,9 % |
| officiel, **5 km** | **56** | 798 | **37 (4,6 %)** | 4,5 % | 90 sur 512 | 319 | **35,8 %** | 43,9 → 43,7 % |
| officiel, 10 km | 91 | 745 | 63 (8,5 %) | 8,6 % | 139 sur 477 | 450 | 59,2 % | 43,9 → 42,7 % |

Les bases comptées sont celles du territoire et d'une marge d'un degré autour (842 pour Centipède,
568 pour le réseau officiel).

- **Peu de zones ont une base libre** : à 5 km, 2,4 % des zones de Centipède et 4,6 % de celles
  du réseau officiel. La station témoin, comme garde de sa propre zone (fausses fixations dues à
  l'atmosphère), ne couvrirait que 2 à 5 % du territoire.
- **Mais chaque témoin surveille les trois bases de sa zone**, et une base qui dérive fausse toutes
  les zones dont elle est un sommet : à 5 km, les témoins voient la dérive des bases qui servent
  23 % (Centipède) à 36 % (officiel) du territoire ; à 10 km, 60 %. C'est là que la station témoin
  est utile : c'est le seul contrôle qui arrête la dérive verticale lente (§ 2.11 a et c).
- Prendre un rayon de 10 km coûte un peu de couverture courte distance (57,9 → 56,2 % pour
  Centipède) : à 5 km, presque rien.
- Réseau Centipède **déclaré** : une base libre qui n'émet pas ne sert à rien ; ces chiffres sont
  un maximum.
- **Reste à faire** (étape 3, régimes) : brancher la station témoin dans la voie VBS+ pour toute
  zone qui en a une, et faire remonter son verdict aux bases de la zone (aujourd'hui elle coupe sa
  zone ; il faut qu'elle fasse écarter la base en cause dans les zones voisines).

### 3.4 Limites

- Géométrie réelle, mesures simulées : mêmes satellites, même atmosphère et même multitrajet que
  le reste du banc ; terrain plat (les hauteurs des stations officielles ne sont pas encore
  utilisées) ; le ciel est celui de 43,6° de latitude quel que soit le site.
- Sept bases par site (les plus proches), un rover, trois graines : des ordres de grandeur. Un
  vrai centre dense a quinze bases à moins de 30 km : la mesure de courbure y serait mieux posée
  qu'avec les sept du banc.
- Réseau Centipède **déclaré** : la sourcetable ne dit pas quelles bases émettent.
- Contour du territoire approché, sans la Corse ni les îles.

## 4. Étape 3, partie 1 : continuité de phase et repli de l'ancre

Mesuré le 21/11/2026, en simulation. Code : `c_port/vbs-plus/src/vp_fabrique.c` (fabrication avec
ancre choisie), `src/vp_niveau.c` (niveau commun des ambiguïtés, session du rover).

### 4.1 En bref

- **Le défaut** (inventaire, § 2.13) : la station virtuelle recopie la phase de sa base d'ancrage.
  Quand l'ancre change, chaque phase saute d'un nombre entier de cycles différent par satellite,
  sans que le rover soit prévenu ; et quand l'ancre se tait, la fabrication actuelle ne rend plus
  rien.
- **Mesure du défaut** : une ancre qui change toutes les minutes, par temps calme, fait tomber le
  taux d'époques fixées de 88,4 % à 8,5 % quand chaque changement est honnêtement annoncé au rover
  (drapeau de saut sur tous les signaux).
- **Le remède** : un **niveau commun des ambiguïtés** tenu pour tout le réseau, et une **session**
  par rover. Avec eux, la même ancre qui change toutes les minutes laisse 86,7 % d'époques fixées,
  sans fausse fixation et sans aucun drapeau de saut aux changements.
- **Ancre muette** (scénario `coupure`) : la station virtuelle continue, fabriquée sur le plan des
  bases qui restent, sans saut de phase à l'aller ni au retour. Sur le réseau de 30 km : 74,5 % →
  85,9 % d'époques fixées, 72 redémarrages du rover → 0, plus aucune époque sans correction.
- **Base écartée par la veille** (`base-saute`, `derive`) : même repli, mais avec un redémarrage
  voulu du rover (il a pu fixer ses ambiguïtés sur des corrections faussées). Réseau de 30 km :
  74 % → 84 % d'époques fixées, et les dernières fausses fixations disparaissent.
- **Le repli est limité à 50 km** entre le rover et la base d'ancrage restante. Sans cette limite,
  le gain est bien plus grand (une base écartée : 56 % → 85 % d'époques fixées), mais un passage
  sur 108 a 6 fausses fixations de plus : la règle de la mission ne passe pas. À reprendre avec le
  troisième régime (§ 4.4).
- **Sur les 99 passages, réglages livrés** : 782 fausses fixations → 778 ; aucun scénario, aucune
  tranche et aucun passage n'en a davantage ; redémarrages du rover dans `coupure` : 234 → 108.
- **Deux idées mesurées et non retenues** : le repli sans limite de portée, et une règle plus
  stricte pour les désaccords de la table (§ 4.6).

### 4.2 Comment c'est fait

**1. Fabriquer avec l'ancre qu'on veut** (`vp_fabrique`). La fabrication portée ancre toujours sur
le sommet le plus proche et ne rend rien s'il se tait. La fabrication VBS+ reprend exactement sa
composition (essai : identique bit à bit avec l'ancre par défaut) et sait en plus :
ancrer sur un autre sommet du même triangle ; fabriquer sur le **plan des moindres carrés** des
bases qui parlent, ancré sur l'une d'elles, quand un sommet du triangle manque ; porter les
mesures d'une base sur une autre avec la correction du réseau (pour mesurer l'écart entre elles).

**2. Le niveau commun** (`vp_niveau`). Mesuré sur une scène : entre deux ancres, la phase d'un
satellite diffère de milliers de cycles, mais d'un **entier** par satellite plus une part commune
à tout un signal (écart à l'entier : 0,05 cycle en moyenne quadratique, toujours moins de 0,4,
bruit et multitrajet des deux bases compris). La table tient donc, pour chaque base, chaque satellite et
chaque signal, l'entier à retirer pour que « phase − entier » ne dépende plus de la base. Elle se
relève à chaque époque sur chaque liaison du réseau :

- un satellite qui se lève, une base qui arrive : son niveau est **posé** sur une voisine ;
- une base dont un signal saute (drapeau de saut, ou désaccord soudain avec ses voisines) : son
  niveau est **relu** sur les voisines, et la phase émise reste continue ;
- un signal qui ne s'accorde plus avec ses voisines (écart de plus de 0,4 cycle à l'entier) : son
  niveau retombe ; il est relu sur les voisines si elles s'accordent à un entier près, sinon le
  signal n'est **pas émis**. C'est un contrôle de fermeture en cycles, par signal, troisième
  fréquence comprise ;
- seuls des entiers de cycles sont retirés des phases.

**3. La session du rover.** Elle met chaque époque fabriquée au niveau commun, et pose **ses
propres** drapeaux de saut et temps de verrouillage : un saut de la base réparé n'est pas un saut
pour le rover ; un signal sans niveau sûr n'est pas émis.

**4. Un rover à une seule horloge.** Trouvé au banc : même sans aucun saut entier, le rover du
dépôt repartait à chaque changement d'ancre. Il n'élimine pas la part commune de chaque signal en
différenciant entre satellites : il estime une seule horloge pour tous ses signaux. Or, d'une ancre
à l'autre, les signaux se décalent les uns par rapport aux autres de plusieurs centaines de mètres
(600 m mesurés : biais des récepteurs, et constantes des liaisons du réseau). La session compare
donc ce qu'elle va émettre à ce qu'elle a émis l'époque d'avant, signal contre signal de référence
(la plus petite bande), et retire le décalage quand il saute, sur la phase comme sur le code. Après
neuf changements d'ancre, les signaux restent accordés à 1,2 cm près, et le code à 1,5 m : pour le
rover, il ne reste qu'un saut d'horloge. Un rover qui différencie entre satellites n'a besoin que
des entiers ; celui-ci a besoin des deux.

### 4.3 Changement d'ancre : l'essai

L'ancre passe d'un sommet du triangle à un autre toutes les 60 secondes (`--alterner-ancre 60`),
neuf passages d'une heure (`calme`, `agitee`, `multitrajet` × trois réseaux), voie VBS+ :

| Scénario, réseau | Sans changement d'ancre | Changement chaque minute, **sans table** (tout est marqué d'un saut) | Changement chaque minute, **niveau commun** |
|---|---|---|---|
| calme, 30 km | 86,7 % ; 0 | 8,6 % ; 0 | **86,0 % ; 0** |
| calme, 60 km | 88,4 % ; 0 | 8,5 % ; 0 | **86,7 % ; 0** |
| calme, 95 km | 86,7 % ; 0 | 8,9 % ; 6 | **87,2 % ; 0** |
| agitée, 30 km | 86,0 % ; 0 | 8,1 % ; 0 | **84,8 % ; 0** |
| agitée, 60 km | 55,4 % ; 0 | 3,2 % ; 7 | **55,2 % ; 0** |
| agitée, 95 km | 0,6 % ; 0 | 0,6 % ; 0 | 0,6 % ; 0 (non servi : garde de courbure) |
| multitrajet, 30 km | 60,4 % ; 51 | 7,8 % ; 55 | **66,9 % ; 22** |
| multitrajet, 60 km | 66,8 % ; 62 | 13,7 % ; 59 | **71,9 % ; 79** |
| multitrajet, 95 km | 49,0 % ; 36 | 9,4 % ; 25 | **53,3 % ; 11** |

(Époques fixées ; fausses fixations. Une graine par case.)

- Par temps calme ou agité, changer d'ancre toutes les minutes ne coûte plus que 0 à 2 points
  d'époques fixées, et n'ajoute aucune fausse fixation. Aux changements, aucun signal n'est marqué
  d'un saut (300 changements, 580 785 signaux émis dans le passage calme de 60 km).
- Dans le scénario `multitrajet`, une des deux ancres a un fort multitrajet et pas l'autre :
  alterner change ce que reçoit le rover (plus d'époques fixées, des fausses fixations en plus ou
  en moins selon le réseau). Cet essai mesure la continuité ; changer d'ancre exprès n'est pas un
  réglage du service.

### 4.4 Ancre muette, base écartée : le repli sur le plan des bases restantes

Quand un sommet du triangle du rover est muet ou écarté par la veille, la partie 2 renvoyait le
rover sur une base seule (nouvelle position de référence : le rover repart de zéro). La partie 3
fabrique la station virtuelle, **à la même position**, sur le plan des moindres carrés des bases
qui restent ; le niveau commun rend le passage invisible.

Contrôles propres au plan :

- un satellite dont une base s'écarte du plan de plus de 5 cm (ionosphère ou part non dispersive)
  est refait sans cette base, puis écarté s'il reste un écart : un entier faux d'un cycle pèse une
  dizaine de centimètres ;
- la garde de courbure s'applique au plan (8 cm) ;
- il faut au moins trois bases et sept satellites ;
- quand la base muette revient, le cœur réseau met jusqu'à dix minutes à refermer ses triangles ;
  pendant ce temps le plan continue, sur les entiers fixés (non encore fermés), sous son propre
  contrôle.

Voie VBS+, neuf passages par scénario (trois par réseau). Époques fixées ; fausses fixations ;
redémarrages du rover :

| Scénario, réseau | Partie 2 (base seule) | **Réglage livré : plan, ancre à moins de 50 km** | Plan sans limite de portée |
|---|---|---|---|
| `coupure`, 30 km | 74,5 % ; 0 ; 72 | **85,9 % ; 0 ; 0** | 85,9 % ; 0 ; 0 |
| `coupure`, 60 km | 72,7 % ; 0 ; 90 | **81,2 % ; 0 ; 36** | 87,8 % ; 0 ; 0 |
| `coupure`, 95 km | 65,3 % ; 1 ; 72 | 65,5 % ; 1 ; 72 (hors de portée) | 85,4 % ; 0 ; 0 |
| `base-saute`, 30 km | 74,3 % ; 2 | **84,8 % ; 0** | 84,8 % ; 0 |
| `base-saute`, 60 km | 58,5 % ; 54 | **72,3 % ; 54** | 87,2 % ; 0 |
| `base-saute`, 95 km | 35,3 % ; 10 | 35,3 % ; 10 (hors de portée) | 84,9 % ; 0 |
| `derive`, 30 km | 74,9 % ; 2 | **83,0 % ; 0** | 83,0 % ; 0 |
| `derive`, 60 km | 58,5 % ; 54 | **71,1 % ; 54** | 85,5 % ; 0 |
| `derive`, 95 km | 35,3 % ; 10 | 35,3 % ; 10 (hors de portée) | 80,5 % ; **12** |

Ce que disent ces chiffres :

- **Sans limite de portée**, le repli donne presque le taux de fix d'un réseau sans panne
  (80 à 88 %), supprime les redémarrages et fait tomber les fausses fixations de ces trois
  scénarios de 133 à 12. **Mais** un passage (`derive`, 95 km, graine 1) en a 12 au lieu de 6 : un
  départ à froid du rover, mal fixé, alors que la station virtuelle repose sur des bases à 59 et
  74 km de lui. Trois graines de plus sur le réseau de 95 km (neuf passages, joués avec et sans le
  repli) : 0 fausse fixation avec le repli, 126 sans. En moyenne le repli est donc bien meilleur ; passage par passage, la
  règle « aucune fausse fixation de plus » ne tient pas. **Mesuré, non retenu tel quel.**
- **Réglage livré : ancre restante à moins de 50 km** (la frontière du troisième régime). Aucun
  passage ne fait pire ; le gain reste entier sur le réseau de 30 km, partiel sur celui de 60 km
  (les rovers proches de la base centrale sont à 54 – 58 km des bases de l'anneau), nul sur celui
  de 95 km. Le troisième régime (suite de l'étape 3) devra dire à quelles conditions servir
  au-delà.
- **Redémarrage voulu quand une base est écartée pour une faute.** Trouvé en mesurant : sans lui,
  le même passage avait 27 fausses fixations. Pendant qu'une base dérive (avant d'être écartée), le
  rover peut fixer ses ambiguïtés sur des corrections faussées ; la continuité les lui ferait
  garder. La session marque donc tous ses signaux d'un saut à cet instant. Une base qui se tait
  n'est pas une faute : la continuité est gardée.
- Tolérance du plan : 5, 3 ou 2 cm d'écart toléré par satellite ne changent pas ce passage (27,
  26, 28 fausses fixations sans le redémarrage voulu) : l'écart des bases au plan ne prévoit pas
  ces fausses fixations. 5 cm est gardé (un entier faux pèse 10 cm).

### 4.5 Les 99 passages

Les 99 passages avec les réglages livrés (garde de courbure, niveau commun, repli par plan à moins
de 50 km). Époques fixées ; fausses fixations.

| Scénario | VRS actuel | VBS+ partie 2 | **VBS+ avec continuité et repli** | Redémarrages du rover : avant → après | Époques sans correction : avant → après |
|---|---|---|---|---|---|
| `calme` | 85,9 % ; 0 | 85,9 % ; 0 | **85,9 % ; 0** | 0 → 0 | 0 → 0 |
| `agitee` | 57,1 % ; 675 | 49,7 % ; 6 | **49,6 % ; 6** | 41 → 42 | 46 → 46 |
| `gradient` | 83,3 % ; 4 | 83,3 % ; 4 | **83,3 % ; 4** | 0 → 0 | 0 → 0 |
| `base-saute` | 62,3 % ; 47159 | 56,2 % ; 66 | **64,7 % ; 64** | 0 → 0 | 78 → 36 |
| `derive` | 75,8 % ; 50597 | 56,4 % ; 66 | **63,7 % ; 64** | 39 → 39 | 78 → 36 |
| `horloge-sat` | 85,9 % ; 0 | 85,9 % ; 0 | **85,9 % ; 0** | 0 → 0 | 0 → 0 |
| `multitrajet` | 58,6 % ; 319 | 59,7 % ; 310 | **59,8 % ; 310** | 89 → 89 | 50 → 50 |
| `bas` | 89,9 % ; 14 | 89,9 % ; 14 | **89,9 % ; 14** | 0 → 0 | 0 → 0 |
| `coupure` | 70,7 % ; 1 | 71,0 % ; 1 | **77,8 % ; 1** | 234 → 108 | 156 → 72 |
| `saut-signal` | 83,0 % ; 99 | 83,0 % ; 99 | **83,0 % ; 99** | 0 → 0 | 0 → 0 |
| `signal-faux` | 52,1 % ; 216 | 52,1 % ; 216 | **52,1 % ; 216** | 0 → 0 | 0 → 0 |
| **Total des fausses fixations** | 99084 | 782 | **778** | | |

| Tranche | VRS actuel | VBS+ partie 2 | **VBS+ avec continuité et repli** |
|---|---|---|---|
| 0–5 km | 74,3 % ; 19651 | 72,5 % ; 164 | **73,8 % ; 160** |
| 5–10 km | 79,1 % ; 20864 | 76,3 % ; 132 | **77,9 % ; 132** |
| 10–15 km | 76,1 % ; 7134 | 78,4 % ; 19 | **80,4 % ; 19** |
| 15–20 km | 75,2 % ; 15077 | 73,8 % ; 105 | **77,9 % ; 105** |
| 20–30 km | 68,6 % ; 14400 | 63,0 % ; 132 | **66,1 % ; 132** |
| 30–40 km | 74,8 % ; 12159 | 71,9 % ; 61 | **74,1 % ; 61** |
| 40–50 km | 65,7 % ; 5541 | 60,7 % ; 104 | **60,8 % ; 104** |
| > 50 km | 65,2 % ; 4258 | 59,6 % ; 65 | **59,6 % ; 65** |

- **Aucun scénario, aucune tranche, aucun des 99 passages n'a plus de fausses fixations** qu'en
  partie 2 ; total 782 → 778.
- Le niveau commun sur ces 99 passages : 126 millions de mesures de liaison accordées, écart à
  l'entier de 0,05 cycle en moyenne quadratique ; 23 843 niveaux posés, 59 relus après un saut,
  6 879 références nouvelles ; 9 783 (base, signal, époque) en désaccord et non émis, surtout dans
  `bas` (satellites bas, 5 705) et `coupure` (2 045).
- Sans station témoin ; `--continuite 0 --sans-repli-plan` rend exactement la partie 2 (vérifié
  fichier contre fichier).
- **Sites réels** (§ 3.3) rejoués avec ces réglages, 54 passages : aucun cas ne fait pire ; la base
  qui saute y gagne un peu (trou de 42 km du réseau officiel : 80,3 % et 10 fausses fixations →
  83,6 % et 0 ; centre dense officiel : 78,2 % → 81,8 %).

### 4.6 Limites et réserves

- **Simulation.** Les récepteurs simulés ont des biais de phase et de code par signal, mais pas de
  quart de cycle entre familles de signaux, pas de GLONASS, pas de changement de biais au
  redémarrage d'un récepteur. GLONASS n'est pas mis au niveau (ses écarts entre récepteurs ne sont
  pas entiers) : ses signaux sont marqués d'un saut à chaque changement d'ancre.
- **Un saut de cycle d'une base** n'est jamais émis faux, mais le cœur réseau retire le satellite
  le temps de le fixer de nouveau (huit minutes dans l'essai). Réparer le saut dans la veille, avant
  le cœur, reste à faire (§ 2.10).
- **Deux bases n'ont pas le même multitrajet** : à chaque changement d'ancre, la station virtuelle
  change de quelques millimètres à 2 cm par satellite. C'est la limite d'une station virtuelle qui
  recopie une base ; elle coûte 0 à 2 points d'époques fixées avec un changement par minute.
- **Désaccord sans saut déclaré : règle plus stricte, mesurée, non retenue.** Quand une base ne
  s'accorde plus avec ses voisines alors qu'aucun saut n'est déclaré, on peut penser que ce sont
  les entiers du réseau qui sont faux : garder le niveau et retirer le satellite de la station
  virtuelle tant que le désaccord dure (`--niveau-garder`). Mesuré sur sept passages : rien ne
  change dans `saut-signal` (23 et 29 fausses fixations), et `signal-faux` empire (54 → 130 et
  65 → 139, avec 904 et 1 210 satellites retirés) : on prive le rover d'un satellite sans guérir
  ses autres signaux. Le réglage livré relit le niveau sur les voisines.
- **`saut-signal` reste à 99 fausses fixations** : elles arrivent plusieurs minutes après le saut,
  aux départs à froid du rover ; le niveau commun ne les voit pas (un seul désaccord par passage).
  Cause non établie ; piste : le cœur réseau refixe le satellite d'une façon qui garde les phases
  entières aux bases mais pas au point du rover. À reprendre avec la réparation des sauts dans la
  veille (§ 2.10).
- **Rover en mouvement** : non essayé (les rovers du banc sont immobiles). La part commune de
  chaque signal dépend aussi des poids du triangle, donc de la position du rover : la session la
  tient continue, mais c'est à mesurer avec un rover qui roule.
- Le constat sur l'interpolation « moindres carrés » du module porté est détaillé au § 4.7.

### 4.7 Défaut constaté dans un module porté : l'interpolation « moindres carrés » de `gv_champ`

**À corriger par qui tient ce code** (demande du propriétaire, 21/11 : à ajouter à la liste des
corrections, et à vérifier dans le Rust). Je ne l'ai pas corrigé : `c_port/` hors `vbs-plus/` n'est
pas modifiable dans cette mission.

| | |
|---|---|
| **Où** | `c_port/vrs/src/gv_champ.c`, fonction `surface` (méthode `GV_MOINDRES_CARRES` de `gv_interpoler`) ; port de `crates/gnss-vrs/src/champ.rs`. Le C étant prouvé identique au Rust, le Rust l'a très probablement aussi (non vérifié). |
| **Ce qui se passe** | Les corrections rendues par `ge_net_core_corrections_from` portent, pour chaque base, une constante commune à tous ses satellites d'une constellation : l'horloge et les biais de son récepteur par rapport à l'ancre (mesuré au banc : −5 810 m et +2 911 m en part non dispersive, −143 m et +69 m en ionosphère, selon la base). `surface` ajuste un plan, satellite par satellite, sur ces valeurs **brutes**. Les poids (écarts-types) et les bases présentes diffèrent d'un satellite à l'autre : la constante de chaque base se mélange donc différemment selon le satellite, et ne s'élimine plus comme une horloge. |
| **Effet mesuré** | Scène calme du banc (7 bases, côté 30 km, rover à 12,5 km, époque 700 s) : la station virtuelle « moindres carrés » s'écarte de la station « linéaire » de **−25 à −88 m en code** et de **+187 à −1 097 cycles en phase** selon le satellite ; entre satellites d'un même signal, 87 cycles d'écart (attendu : une fraction de cycle). Un rover ne peut rien en faire. |
| **Pourquoi ce n'était pas vu** | Le service et le banc n'utilisent que la méthode linéaire (`GV_LINEAIRE`), qui prend ses valeurs dans `gv_erreurs_triangle`, où la médiane de chaque constellation est retirée. Avec des horloges de récepteurs identiques, le défaut ne se verrait pas non plus. |
| **Reproduire** | `cd c_port/vbs-plus && make CC=clang-18 && build/clang-18/t_fabrique constat-moindres-carres` (affiche les écarts par satellite ; code dans `tests/t_fabrique.c`, fonction `constat_moindres_carres`). |
| **Correction proposée** | Avant l'ajustement, retirer à chaque base la médiane de ses corrections par constellation (ionosphère d'une part, part non dispersive d'autre part), comme le fait `vp_fabriquer_plan` (`c_port/vbs-plus/src/vp_fabrique.c`) : ce qui est retiré est commun à une constellation, donc une horloge pour le rover. Avec cette correction, mon plan des bases restantes s'accorde avec la méthode linéaire à 0,15 cycle près (essai `une_ancre_qui_se_tait_est_remplacee_sans_saut_de_phase`). |

## 5. Étape 3, partie 2 : régimes courte et moyenne distance, station témoin par base

Mesuré le 21/11/2026, en simulation. Décisions du propriétaire du 21/11 reprises ici : repli par
plan limité à 50 km ; proximité en secours à 5 km ; station témoin à 5 km au plus, moyenne sur deux
minutes.

### 5.1 En bref

- **Courte distance : l'interpolation reste utile dès 5 km.** Entre 5 et 15 km d'une base, la
  station virtuelle fixe 77 à 83 % des époques, la base seule vue du rover 31 à 59 %. L'idée
  « pas d'interpolation inutile » ne vaut donc, au plus, que sous 5 km ; et même là, la retenir
  comme règle ajoute des fausses fixations (778 → 952 sur les 99 passages). **Non retenue.**
- **Proximité en secours, retenue à 5 km** : quand la station virtuelle n'est pas servable (ni
  triangle ni plan), le rover reçoit la base la plus proche **vue de sa propre position** : la
  position annoncée ne change pas, il ne repart pas. 778 → **744** fausses fixations, aucun
  passage n'en a davantage. À 15 km : un passage en a 5 de plus ; à 50 km : 143 de plus par
  atmosphère agitée.
- **Moyenne distance : masque d'élévation, non retenu.** Ne plus émettre les satellites bas
  au-delà de 15 km de l'ancre fait monter les fausses fixations (10 → 61 à 15°, 208 à 20°) : le
  rover a besoin de ses satellites, même bas.
- **Station témoin qui juge sa base voisine** : elle voit une antenne qui monte de 12 mm/min à
  6 cm (la veille : 22 cm) et le VBS+ ne fait alors plus de fausse fixation sur le réseau de
  30 km (1 007 → 0). Mais sur les 99 passages elle fait **monter** les fausses fixations
  (778 → 1 061) : elle écarte la base centrale là où elle n'est que dégradée, et les rovers,
  privés de leur base la plus proche, retombent sur des bases lointaines. **Option du banc, pas un
  réglage par défaut ; à remesurer après le troisième régime**, qui change ce que reçoit un rover
  loin de toute base.
- **Réglages livrés après cette partie** : § 5.6.

### 5.2 Courte distance : faut-il interpoler ?

**Proximité** (`vp_fabriquer_proche`) : les mesures de la base la plus proche, portées à la
position du rover sans aucune correction du réseau. C'est la base seule, mais annoncée à la
position du rover : passer de la station virtuelle à la proximité ne fait pas repartir le rover,
et ne dépend pas de l'état du réseau.

*Proximité toujours, à moins de 15 km* (six passages : `calme`, `agitee`, `multitrajet`,
`gradient`, réseaux de 30 et 60 km), époques fixées ; fausses fixations :

| Tranche | Base seule (référence) | Station virtuelle | Proximité toujours |
|---|---|---|---|
| 0–5 km | 73,3 % ; 0 | 80,8 % ; 40 | 79,7 % ; 0 |
| 5–10 km | 72,3 % ; 2 | **82,5 % ; 5** | 58,5 % ; 6 |
| 10–15 km | 50,5 % ; 4 | **76,9 % ; 0** | 30,8 % ; 9 |

Sous 5 km, la proximité vaut la station virtuelle sur ces six passages. Mais sur les 99 passages
(« proximité toujours à moins de 5 km », `--proche-toujours 5`) :

| | Avant | Proximité toujours sous 5 km |
|---|---|---|
| Fausses fixations, total | 778 | **952** |
| `signal-faux` | 52,1 % ; 216 | 49,9 % ; **430** |
| `bas` | 89,9 % ; 14 | 86,2 % ; 14 |
| `multitrajet` | 59,8 % ; 310 | 59,4 % ; 270 |
| Tranche 0–5 km | 73,8 % ; 160 | 69,8 % ; **330** |

Quand un signal de la base devient faux, la station virtuelle le dilue (il ne pèse que le poids de
cette base dans le triangle) ; la proximité l'envoie tel quel au rover. **Mesurée, non retenue.**
La règle de la mission « courte distance : pas d'interpolation inutile » ne trouve pas d'appui
dans ce banc : l'interpolation n'y est jamais inutile.

*Proximité en secours seulement* (quand ni le triangle ni le plan ne servent), selon la distance
admise entre le rover et la base :

| Distance admise | Mesure | Fausses fixations | Verdict |
|---|---|---|---|
| sans limite, ou 50 km | six passages | `agitee`, 60 km : 0 → **143** | le rover garde ses ambiguïtés alors que la correction passe d'un coup de l'interpolation à la base seule : écarté |
| 15 km | 99 passages | 778 → 748 ; un passage en a 5 de plus (`multitrajet`, 30 km, graine 2 : 17 → 22) | non retenu |
| **5 km** | 99 passages | 778 → **744** ; aucun scénario, tranche ni passage n'en a davantage ; redémarrages du rover dans `multitrajet` : 89 → 79 | **retenu** (`VP_PROCHE_KM`) |

La proximité ne sert que dans `multitrajet` et `coupure` (les seuls scénarios où le rover proche
d'une base se retrouve sans triangle ni plan).

### 5.3 Moyenne distance

Ce qui est livré pour la moyenne distance vient des parties précédentes : interpolation plane
dans le triangle, garde de courbure à 8 cm (§ 2.11 b), plan des bases restantes quand un sommet
manque, ancre à moins de 50 km (§ 4.4), mode dégradé annoncé (base seule) sinon.

*Masque d'élévation selon la distance* (étape 2 de la mission : « masque d'élévation et poids qui
dépendent de la distance rover–bases ») : au-delà de 15 km de l'ancre, les satellites sous 15° ou
20° ne sont plus émis (`--masque-moyen`). Les 27 passages d'atmosphère :

| | Sans masque | Masque 15° | Masque 20° |
|---|---|---|---|
| Fausses fixations, total | 10 | **61** | **208** |
| `agitee`, 60 km | 61,3 % ; 0 | 60,7 % ; 45 | 61,1 % ; 192 |
| `gradient`, 95 km | 77,2 % ; 4 | 75,8 % ; 10 | 78,2 % ; 10 |
| Tranche 20–30 km | 59,7 % ; 0 | 59,3 % ; 9 | 63,8 % ; 131 |

**Mesuré, non retenu** : avec moins de satellites, le rover valide plus facilement des ambiguïtés
fausses. Nous ne contrôlons pas la pondération du rover ; lui retirer des satellites n'est pas un
moyen de la remplacer.

Le modèle spatial « à gradient contrôlé » (krigeage, surface ionosphérique régionale, gradients
troposphériques) est l'objet de la septième piste et de la quatrième piste du complément 2 : § à
venir.

### 5.4 Station témoin : juger chaque base, et pas seulement sa zone

La garde du témoin de la partie 2 (§ 2.11 c) coupe **sa zone** quand sa propre position se
fausse ; elle ne dit pas quelle base est en cause. Ici (`--temoin-par-base`), la station témoin
reçoit chaque base proche, portée jusqu'à elle sans correction du réseau (proximité), et tient une
garde par base (celle du module porté). Une base retirée est écartée pour toute la voie VBS+, comme
par la veille : le réseau se passe d'elle, le rover repart, le plan des bases restantes prend le
relais.

*Jusqu'à quelle distance le verdict est-il sûr ?* Sans aucune faute, bases écartées à tort
(deux passages par case) :

| Distance du témoin à la base | `calme` | `agitee` | `gradient` | `bas` |
|---|---:|---:|---:|---:|
| 2,5 km, moyenne sur 20 époques (réglage du module) | 0 | 0 | 0 | 2 |
| 5 km, 20 époques | 0 | 0 | 0 | 3 |
| 10 km, 20 époques | 0 | 2 | 0 | 2 |
| 15 km, 20 époques | 1 | 3 | 1 | 5 |
| 2,5 km, **moyenne sur 120 époques** | — | 0 | — | 0 |
| 5 km, **120 époques** | — | 0 | — | 1 |

D'où le réglage décidé : **5 km au plus, moyenne sur deux minutes**. Sur les réseaux réels, une
base libre est par définition à moins de 5 km d'une base gardée (§ 3.4 bis) : c'est cette voisine
qu'elle peut juger.

*Dérive verticale* (défaut du § 2.11 a), base centrale qui monte à partir de 600 s, station
témoin à 5 km d'elle, fausses fixations du VBS+ :

| Réseau | 12 mm/min, sans témoin | 12 mm/min, avec | 3 mm/min (6 cm en tout), sans | 3 mm/min, avec |
|---|---:|---:|---:|---:|
| 30 km | 1 007 | **0** | 12 | **0** |
| 60 km | 1 510 | **54** | 37 | 54 |
| 95 km | 673 | **6** | 0 | 6 |

La station témoin écarte la base à 883 s (12 mm/min : 5,7 cm de dérive) et vers 1 540 – 1 630 s
(3 mm/min : 5 cm) ; la veille, à 1 730 s (22 cm) ou jamais. Pour la dérive rapide, le gain est
net. Pour la dérive lente et petite (6 cm, sous le seuil de fausse fixation en hauteur), écarter
la base **coûte** sur les réseaux de 60 et 95 km : les rovers, à plus de 50 km des bases
restantes, retombent sur une base seule lointaine.

*Les 99 passages* (station témoin à 5 km de la base centrale, 120 époques, sans garde de zone) :

| | Sans témoin | Témoin par base |
|---|---|---|
| Fausses fixations, total | 778 | **1 061** |
| `bas` | 89,9 % ; 14 | 79,7 % ; **61** |
| `signal-faux` | 52,1 % ; 216 | 58,7 % ; **489** |
| `multitrajet` | 59,8 % ; 310 | 59,4 % ; 273 |
| Autres scénarios | inchangés | inchangés (aucune base écartée) |

La station témoin écarte la base centrale dans 16 passages :

- `bas` (7 passages) : **tous** les récepteurs ont le multitrajet des satellites bas, station
  témoin comprise ; sa ligne de base seule avec la base centrale prend 5,0 cm de biais en hauteur
  vers 2 500 s. La base n'est pas en faute. Les rovers perdent leur base la plus proche : sur le
  réseau de 95 km ils sont alors hors de portée du plan et retombent sur une base seule à plus de
  55 km (42 fausses fixations dans un passage) ;
- `signal-faux` (7 passages) : la base a bien un signal faux, le verdict est juste ; mais après
  l'exclusion, le plan des bases restantes fait plus de fausses fixations que la station
  virtuelle qui diluait le signal (cause non établie : le réseau garde peut-être des entiers
  faussés par ce signal) ;
- `multitrajet`, 60 km (2 passages) : 3,0 cm de biais en plan.

**Mesuré, non retenu comme réglage par défaut.** Le jugement par base est plus sévère que ce que
subit le rover : il regarde la base **seule**, alors que la station virtuelle dilue ses défauts.
Deux suites : (1) le troisième régime (ne plus servir de base seule lointaine) changera le prix
d'une exclusion, et la mesure sera refaite ; (2) n'écarter que sur une **dérive** de la hauteur
(et pas sur un biais), à étudier. L'option reste dans le banc : `--temoin KM --temoin-par-base
--temoin-portee 6 --temoin-biais-n 120`.

### 5.5 Les 99 passages avec les réglages livrés

Garde de courbure, niveau commun, plan des bases restantes (ancre à moins de 50 km), proximité en
secours à 5 km ; sans station témoin. Par rapport au § 4.5, seuls `multitrajet` et `coupure`
changent :

| Scénario | Partie 3.1 | Avec proximité en secours |
|---|---|---|
| `multitrajet` | 59,8 % ; 310 ; 89 redémarrages | 59,8 % ; **276** ; 79 redémarrages |
| `coupure` | 77,8 % ; 1 | 77,4 % ; 1 |
| **Total des fausses fixations** | 778 | **744** |

Aucun scénario, aucune tranche et aucun passage n'a plus de fausses fixations. Sites réels (§ 3.3)
rejoués, 54 passages : inchangés au chiffre près.

### 5.6 Régimes livrés à ce stade

| Situation du rover | Ce qu'il reçoit | D'où vient la règle |
|---|---|---|
| Dans un triangle sain, champ pas trop courbe | station virtuelle interpolée, ancrée sur le sommet le plus proche, au niveau commun | parties 1 et 2 de l'étape 2, § 4 |
| Un sommet muet ou écarté, une base restante à moins de 50 km | station virtuelle sur le plan des bases restantes, même position, sans saut de phase ; rover relancé si la base est écartée pour une faute | § 4.4 |
| Ni triangle ni plan, une base qui parle à moins de 5 km | proximité : cette base, vue de la position du rover, sans saut de phase | § 5.2 |
| Champ trop courbe (garde), ou rien de ce qui précède | mode dégradé annoncé : la base seule la plus proche (le rover repart) | § 2.11 b ; à revoir au troisième régime |

Les règles propres au-delà de 50 km et au bord du réseau sont au § 6 (tableau à jour : § 6.11).

### 5.7 Limites

- Simulation ; un seul modèle de rover (celui du dépôt, à une seule horloge), immobile. Les
  frontières de distance (5 km, 50 km) ne sont pas franchies par un rover qui roule : le niveau
  commun et la session rendent le passage continu par construction, mais ce n'est pas mesuré.
- La station témoin du banc est placée à la main à 5 km de la base centrale ; le banc n'a pas de
  base « libre » au sens du § 3.4 bis.
- Les réglages de la garde du témoin (3 cm en plan, 5 cm en hauteur) sont ceux du module porté ;
  seule la durée de la moyenne a été mesurée.

## 6. Étape 3, partie 3 : troisième régime (au-delà de 50 km) et bord du réseau

Mesuré le 21/11/2026, en simulation. Code : `src/vp_fabrique.c` (plan des bases : écart brut,
courbure ramenée au point, gain d'extrapolation, troposphère du point), `src/vp_niveau.c` (niveau
commun sur des liaisons sans triangle), `banc/` (tranches 50–75, 75–100 et plus de 100 km, réseau
troué, rovers hors du réseau).

### 6.1 En bref

- **Le banc va plus loin** : trois tranches de plus (50–75, 75–100, plus de 100 km), un réseau
  **troué** (`--sans-centre` : six bases en anneau, la base la plus proche est à 31–91 km) et des
  rovers **hors du réseau** (`--hors-reseau` : de 4 à 38 km au-delà de son bord).
- **Avant cette partie**, un rover au bord du réseau, ou à plus de 50 km de toute base, n'avait
  droit qu'à la base seule la plus proche, quelle que soit sa distance. Mesure : à 50–75 km, par
  temps calme, la base seule fixe 41 % des époques, **dont 67 fausses** ; au bord d'un réseau de
  30 km, 76 % dont 157 fausses.
- **Le droit de ne pas servir** (retenu) : une base seule à plus de 50 km n'est plus servie en
  phase. Le rover reçoit le code seul : il garde une position au mètre, il ne peut plus fixer.
- **Dans un trou, à moins de 50 km d'une base** (retenu) : le plan des bases sert, sous une
  garde. Par temps calme, 85 % d'époques fixées au lieu de 50 à 60 % avec la base seule ; et les
  fausses fixations que la logique de la partie 2 faisait dans un trou par atmosphère troublée
  (989 sur le banc étendu) tombent à 7, celles de la base seule.
- **Bord du réseau** (retenu) : la station virtuelle est fabriquée sur le plan des bases, en
  extrapolation, sous quatre contrôles. Par temps calme, au bord d'un réseau de 30 km : 79,7 %
  d'époques fixées et **aucune** fausse fixation, au lieu de 75,9 % et 157 ; site réel « bord
  côtier » des stations officielles : 86 fausses fixations → 2. Par atmosphère troublée, les
  contrôles la refusent et le rover garde la base seule, comme avant.
- **Plan des bases sans limite de distance** (remesuré, comme demandé ; **non retenu**) : dans un
  trou, il fixe plus de 80 % des époques jusqu'à 91 km de la base la plus proche par temps calme,
  sans aucune fausse fixation, et aucun des 99 passages du banc n'a plus de fausses fixations.
  Mais sur un site réel (le trou de Centipède, quand la base la plus proche saute), il en fait
  474 là où il y en avait 3. La limite de 50 km reste donc le réglage livré ; le plan sans limite
  reste une option (`--plan-portee 0`). Décision à prendre : § 6.5.
- **Les 99 passages avec les réglages livrés** : 744 fausses fixations → **616**, aucun passage
  et aucune tranche d'un passage n'en a une de plus. Prix : quand la base centrale est écartée ou
  muette sur les grands réseaux, les rovers à plus de 50 km des bases restantes ne fixent plus
  (`base-saute` : 64,7 % → 57,8 % d'époques fixées ; `derive` : 63,7 % → 57,0 % ; `coupure` :
  77,4 % → 75,6 %).
- **Station témoin par base, remesurée** avec le troisième régime : toujours non retenue
  (§ 6.9).
- **Un défaut trouvé et corrigé** grâce au site réel « bord côtier » : § 6.7.
- **Une erreur de mesure de ma part, trouvée et corrigée** : § 6.13.

### 6.2 Ce qui a été ajouté au banc

| Ajout | Détail |
|---|---|
| Tranches de distance | 50–75 km, 75–100 km, plus de 100 km (l'ancienne tranche « plus de 50 km » est devenue 50–75 km ; les anciens fichiers de compteurs se relisent) |
| Réseau troué | `--sans-centre` : la base centrale n'existe pas. Réseau de 60 km : rovers à 31, 40 et 55 km de la base la plus proche. Réseau de 95 km : 55, 60, 74 et 91 km |
| Bord du réseau | `--hors-reseau` : rovers hors du réseau, sur la bissectrice d'un côté. Réseau de 30 km : à 4, 10 et 19 km du bord (15,5, 18 et 24 km de la base la plus proche). Réseau de 60 km : à 8, 20 et 38 km du bord (31, 36 et 48 km) |
| Sites réels | les sites « bord côtier » et « trou » de Centipède et des stations officielles (§ 3.3), rejoués |

Chaque cas : atmosphère calme, front (`gradient`), agitée ; trois graines ; une heure notée.

### 6.3 Dans un trou du réseau

**Ce qui manquait.** Dans un réseau troué, la fabrication portée ne sert rien. Le repli par plan
de la partie 1 s'y engageait (la base centrale muette laisse un triangle incomplet), mais sans
garde, et sur un niveau commun qui ne se relevait pas : il fixait moins bien qu'il ne pouvait par
temps calme, et faux par atmosphère troublée (989 fausses fixations, colonne « avant » du tableau
plus bas). Deux corrections, et une garde :

- le **niveau commun** (§ 4.2) ne se relevait que sur des entiers « fermés » sur un triangle.
  Dans un anneau de bases, aucun triangle ne ferme jamais. Il prend maintenant les entiers fixés
  des liaisons qui n'appartiennent à aucun triangle vivant ; l'accord entre liaisons, qu'il vérifie
  déjà, tient lieu de fermeture (essai :
  `dans_un_reseau_troue_le_plan_sert_sans_triangle_et_mesure_la_courbure`) ;
- la **proximité** (§ 5.2) et le plan portent maintenant la **troposphère du point** du rover et
  non celle de l'ancre : le rover modélise la troposphère de sa station de référence à la position
  annoncée (essai : `la_proximite_porte_la_troposphere_du_point` ; 47 cm d'écart entre un satellite
  haut et un satellite bas pour 400 m d'altitude).

**La garde du plan.** Sans contrôle, le plan des bases fabrique une station virtuelle même quand
le champ n'est pas plan. Mesure, une graine, taux d'époques fixées ; fausses fixations :

| Cas | Plan sans garde | **Garde : pire satellite à 8 cm** | Avec en plus : satellite médian à 2 cm | Base seule |
|---|---|---|---|---|
| Trou 60 km, calme | 85,6 % ; 0 | **85,6 % ; 0** | 84,9 % ; 0 | 36,1 % ; 66 |
| Trou 60 km, front | 84,1 % ; 2 | **46,5 % ; 0** | 5,0 % ; 0 | 6,1 % ; 0 |
| Trou 60 km, agitée | 8,6 % ; **150** | **0,1 % ; 7** | 0,1 % ; 7 | 0,1 % ; 7 |
| Trou 95 km, calme | 85,6 % ; 0 | **85,6 % ; 0** | 83,5 % ; 0 | 3,8 % ; 0 |
| Trou 95 km, front | 76,0 % ; **34** | **12,3 % ; 1** | 0,1 % ; 1 | 0,1 % ; 1 |
| Trou 95 km, agitée | 2,3 % ; **79** | **0,0 % ; 0** | 0,0 % ; 0 | 0,0 % ; 0 |

La garde regarde, pour chaque satellite, de combien les bases s'écartent du plan **avant** tout
retrait (écart « brut »). Par temps calme, le pire satellite s'écarte de 2 à 3 cm en moyenne (7 à
8 cm au plus) ; par atmosphère agitée, de 19 à 28 cm. Seuil retenu : **8 cm pour le pire
satellite** (le seuil de la garde de courbure), avec la même hystérésis (retour à la moitié du
seuil).

Un second critère a été essayé : le satellite médian à plus de 2 cm du plan (1 cm par temps
calme, 8 à 11 cm par atmosphère agitée). **Mesuré, non retenu à l'intérieur du réseau** : il ne
retire aucune fausse fixation de plus (tableau ci-dessus, et trois graines : aucune fausse
fixation sans lui dans les trous) et il coûte la disponibilité sur un front (trou de 60 km, trois
graines : 32,5 % d'époques fixées sans lui, 7,0 % avec). Il est retenu **hors du réseau**
seulement (§ 6.6).

Sur les 99 passages, la garde du plan ne change rien (744 fausses fixations avant et après,
aucun passage différent en fausses fixations).

**Résultats, trois graines.** « Avant » : la logique de la partie 2 rejouée sur ces nouvelles
scènes (dans un trou, son plan s'engageait sans garde ni niveau commun : d'où ses fausses
fixations par atmosphère troublée).

| Réseau troué | Atmosphère | Distance à la base la plus proche | Base seule | VBS+ avant (partie 2) | **VBS+ livré** | Plan sans limite (option) |
|---|---|---|---|---|---|---|
| 60 km | calme | 30–40 km | 60,7 % ; 0 | 72,9 % ; 0 | **85,1 % ; 0** | 86,1 % ; 0 |
| 60 km | calme | 40–50 km | 49,9 % ; 1 | 70,5 % ; 0 | **86,4 % ; 0** | 85,3 % ; 0 |
| 60 km | calme | 50–75 km | 40,8 % ; 67 | 40,8 % ; 67 | **0,0 % ; 0** | 82,5 % ; 0 |
| 60 km | front (`gradient`) | 30–40 km | 7,0 % ; 0 | 42,8 % ; 8 | **32,5 % ; 0** | 31,0 % ; 0 |
| 60 km | front (`gradient`) | 40–50 km | 2,4 % ; 0 | 47,9 % ; 173 | **26,6 % ; 0** | 24,6 % ; 0 |
| 60 km | front (`gradient`) | 50–75 km | 2,8 % ; 0 | 2,8 % ; 0 | **0,0 % ; 0** | 24,2 % ; 0 |
| 60 km | agitée | 30–40 km | 3,2 % ; 0 | 27,0 % ; 450 | **3,2 % ; 0** | 3,2 % ; 0 |
| 60 km | agitée | 40–50 km | 0,1 % ; 7 | 4,6 % ; 358 | **0,1 % ; 7** | 0,1 % ; 7 |
| 60 km | agitée | 50–75 km | 0,0 % ; 0 | 0,0 % ; 0 | **0,0 % ; 0** | 0,0 % ; 0 |
| 95 km | calme | 50–75 km | 18,6 % ; 4 | 18,6 % ; 4 | **0,0 % ; 0** | 85,2 % ; 0 |
| 95 km | calme | 75–100 km | 6,0 % ; 1 | 6,0 % ; 1 | **0,0 % ; 0** | 82,0 % ; 0 |
| 95 km | front (`gradient`) | 50–75 km | 0,4 % ; 2 | 0,4 % ; 2 | **0,0 % ; 0** | 4,0 % ; 0 |
| 95 km | front (`gradient`) | 75–100 km | 0,6 % ; 44 | 0,6 % ; 44 | **0,0 % ; 0** | 4,6 % ; 0 |
| 95 km | agitée | 50–75 km | 0,5 % ; 0 | 0,5 % ; 0 | **0,0 % ; 0** | 0,0 % ; 0 |
| 95 km | agitée | 75–100 km | 0,0 % ; 0 | 0,0 % ; 0 | **0,0 % ; 0** | 0,0 % ; 0 |

À moins de 50 km d'une base, le plan gagne par temps calme (85 % au lieu de 71–73 %) et retire
toutes les fausses fixations que la partie 2 faisait sur un front ou par atmosphère agitée (8,
173, 450 et 358 → 0, 0, 0 et 7, ces 7 étant celles de la base seule). Au-delà de 50 km, les
réglages livrés ne font plus fixer : c'est le § 6.4, et le prix de la limite du § 6.5.

### 6.4 Le droit de ne pas servir

Quand ni triangle, ni plan, ni proximité ne servent, la voie VBS+ renvoyait la base seule la plus
proche, à n'importe quelle distance. Au-delà de 50 km, cette base seule fait fixer peu, et faux :
le tableau du § 6.3 en donne la mesure (colonne « base seule » : 67 fausses fixations à 50–75 km
par temps calme, 44 à 75–100 km sur un front).

Réglage livré (`VP_LOIN_KM`, 50 km) : une base seule à plus de 50 km n'est servie qu'en **code**.
Le rover garde une position au mètre et ne peut pas fixer : aucune fausse fixation possible.
C'est le « mode dégradé annoncé » de la mission ; quand le PPP-RTK existera, c'est ici qu'il
prendra le relais. Mesuré aussi : ne rien envoyer du tout (`--loin-mode rien`) donne les mêmes
compteurs de fixation ; le code seul a été préféré parce qu'il laisse une position au rover.

### 6.5 Plan des bases sans limite de distance : remesuré, non retenu

La partie 1 limitait le plan à une ancre à moins de 50 km, parce qu'un passage (`derive`, réseau
de 95 km, graine 1) passait de 6 à 12 fausses fixations sans cette limite. Remesuré ici avec les
contrôles du troisième régime (garde du plan, rupture à l'exclusion d'une base, troposphère du
point, code seul au-delà de 50 km d'une base seule).

**Sur les 99 passages :**

| | Limite de 50 km (livré) | Sans limite |
|---|---|---|
| Fausses fixations, total | **616** | 621 |
| `base-saute` | 57,8 % ; 0 | 85,8 % ; 0 |
| `derive` | 57,0 % ; 0 | 83,2 % ; 6 |
| `coupure` | 75,6 % ; 1 ; 108 redémarrages | 86,5 % ; 0 ; aucun redémarrage |
| Passages avec plus de fausses fixations qu'en partie 2 | aucun | aucun |
| Tranches d'un passage avec plus de fausses fixations | aucune | **une** : `derive`, 95 km, graine 1, tranche 40–50 km : 0 → 5 (et 6 → 1 dans la tranche 30–40 km du même passage) |

Les fausses fixations du passage `derive`, 95 km, graine 1 ont été regardées une à une : ce sont
des **écarts de hauteur de 10 à 13 cm**, avec une erreur en plan de 2 à 20 mm. Les entiers sont
justes ; la hauteur d'une solution fixée à 56–74 km de toutes les bases a un écart-type de 3 cm
(1,6 cm avant que la base centrale soit écartée), et elle dépasse de temps en temps le seuil de
10 cm qui définit une fausse fixation. Trois remèdes essayés sur ce passage, sans effet ou
pires : écart toléré d'une base au plan resserré à 3 puis 2 cm (15 et 22 fausses fixations au
lieu de 6), masque d'élévation à 15° et 20° (11 et 96).

**Dans les trous simulés** (dernière colonne du tableau du § 6.3) : aucune fausse fixation de
plus, et plus de 80 % d'époques fixées de 50 à 91 km par temps calme, là où les réglages livrés
n'en fixent aucune.

**Sur les sites réels** (§ 6.7), le plan sans limite est **nettement mauvais dans un cas** : le
trou de Centipède (bases de 65 à 76 km, mal réparties : quatre à l'ouest, deux à l'est), quand
la base la plus proche saute et se fait écarter. Trois graines : 0, 3 et 0 fausses fixations en
partie 2 ; **135, 125 et 214** avec le plan sans limite (33 % d'époques fixées). Cause non
établie ; le gain géométrique du plan y est de 0,37 à 0,39, contre 0,24 à 0,27 dans l'anneau
régulier du banc.

**La règle de la mission (aucune fausse fixation de plus, passage par passage) n'est donc pas
tenue sur un réseau réel : la limite de 50 km reste le réglage livré.** Le plan sans limite reste
dans le banc (`--plan-portee 0`).

### 6.6 Bord du réseau : extrapoler, mais sous contrôle

Hors du réseau, le plan des bases extrapole. Sans contrôle propre au bord (la garde du plan
seule, pire satellite à 8 cm) :

| Cas (trois graines) | Base seule | Plan en extrapolation, sans contrôle propre au bord |
|---|---|---|
| Bord 30 km, calme, 15–20 km | 75,9 % ; 157 | 85,3 % ; **0** |
| Bord 30 km, front, 15–20 km | 50,2 % ; 4 | 82,6 % ; **48** |
| Bord 30 km, agitée, 15–20 km | 44,2 % ; 106 | 36,4 % ; **123** |
| Bord 30 km, agitée, 20–30 km | 3,5 % ; 0 | 2,0 % ; **22** |
| Bord 60 km, calme, 30–40 km | 69,7 % ; 133 | 85,1 % ; **0** |

Excellent par temps calme, dangereux dès que l'atmosphère bouge : hors du réseau, l'écart des
bases au plan ne dit plus l'erreur au point du rover, qui grandit comme le carré de la distance.
« Hors du réseau » se décide par la géométrie, à chaque époque : vu du rover, plus de 180°
d'azimut sans base utilisable. Quatre contrôles propres au bord ont été ajoutés, et mesurés :

1. **Courbure ramenée au point.** Pour chaque satellite, une surface « plan plus courbure » est
   ajustée sur les mêmes bases ; si elle s'écarte du plan, *au point du rover*, de plus de 3 cm, ou
   si elle ne peut pas être ajustée, le satellite n'est pas émis.
2. **Délai après un refus.** Après un refus pour courbure, pas de nouvel essai avant 10 minutes :
   la perturbation qui vient de passer sur le réseau continue vers le rover, que les bases ne
   voient plus.
3. **Gain d'extrapolation.** C'est une grandeur de pure géométrie : de combien le plan amplifie
   le bruit des bases au point du rover. 0,23 à 0,30 à l'intérieur d'un réseau régulier ; 0,29 à
   4 km de son bord, 0,35 à 10 km, 0,44 à 19 km (réseau de 30 km ; mêmes valeurs à 8, 20 et 38 km
   d'un réseau de 60 km). Limite retenue : **0,40**. Le rover le plus lointain est refusé : il lui
   restait 1 à 11 fausses fixations de plus par passage, quel que soit le réglage des deux
   premiers contrôles.
4. **Garde du plan durcie.** Hors du réseau, le second critère de la garde (§ 6.3) s'applique :
   le satellite médian à moins de 2 cm du plan, jugé sur sept satellites au moins. Sans lui, un
   passage (bord de 60 km, front, graine 1) gagnait 3 fausses fixations : une fixation fausse de
   trois secondes à 41 cm en hauteur, sur le rover le plus proche du réseau, là où le contrôle de
   courbure au point n'a pas de prise (pour ce point, la courbure et le plan ne se distinguent
   pas).

Balayage des deux premiers contrôles (bord de 30 km, front, trois graines, tous rovers ;
fausses fixations par graine ; « base seule » : 0, 4, 0) :

| Réglage | Graine 1 | Graine 2 | Graine 3 |
|---|---|---|---|
| Courbure au point 5 cm | 0 | 13 | 0 |
| Courbure au point 3 cm | 1 | 7 | 0 |
| Courbure 3 cm et délai de 10 min | 1 | 1 | 0 |
| Courbure 2 cm et délai de 10 min | 4 | 1 | 0 |

(Les fausses fixations de plus sont toutes sur le rover le plus lointain, que la limite de gain
écarte.)

**Résultats avec les quatre contrôles, trois graines :**

| Réseau | Atmosphère | Distance à la base la plus proche | Base seule | VBS+ avant (partie 2) | **VBS+ livré** |
|---|---|---|---|---|---|
| 30 km | calme | 15–20 km | 75,9 % ; 157 | 75,9 % ; 157 | **79,7 % ; 0** |
| 30 km | calme | 20–30 km | 74,9 % ; 0 | 74,9 % ; 0 | **74,9 % ; 0** |
| 30 km | front (`gradient`) | 15–20 km | 50,2 % ; 4 | 50,2 % ; 4 | **53,6 % ; 4** |
| 30 km | front (`gradient`) | 20–30 km | 35,9 % ; 0 | 35,9 % ; 0 | **35,9 % ; 0** |
| 30 km | agitée | 15–20 km | 44,2 % ; 106 | 44,2 % ; 106 | **44,2 % ; 106** |
| 30 km | agitée | 20–30 km | 3,5 % ; 0 | 3,5 % ; 0 | **3,5 % ; 0** |
| 60 km | calme | 30–40 km | 69,7 % ; 133 | 69,7 % ; 133 | **75,0 % ; 72** |
| 60 km | calme | 40–50 km | 64,0 % ; 0 | 64,0 % ; 0 | **64,0 % ; 0** |
| 60 km | front (`gradient`) | 30–40 km | 5,7 % ; 2 | 5,7 % ; 2 | **5,7 % ; 2** |
| 60 km | front (`gradient`) | 40–50 km | 0,3 % ; 0 | 0,3 % ; 0 | **0,3 % ; 0** |
| 60 km | agitée | 30–40 km | 6,8 % ; 16 | 6,8 % ; 16 | **6,8 % ; 16** |
| 60 km | agitée | 40–50 km | 0,0 % ; 0 | 0,0 % ; 0 | **0,0 % ; 0** |

Par temps calme, le rover proche du bord gagne des époques fixées et perd les fausses
fixations de la base seule (157 → 0 ; 133 → 72 au bord d'un réseau de 60 km, où la garde durcie
laisse encore le rover une partie du temps sur la base seule). Sur un front, les contrôles ne
laissent passer que peu de chose (50,2 % → 53,6 %) ; par atmosphère agitée, rien. Le rover le
plus lointain (tranches 20–30 et 40–50 km) n'est jamais servi en extrapolation.

### 6.7 Sites réels rejoués

Mêmes sites qu'au § 3.3 (sept bases aux positions réelles, arrondies), mêmes scénarios, trois
graines.

| Réseau | Site | Scénario | Base seule | VBS+ avant (partie 2) | **VBS+ livré** | Plan sans limite (option) |
|---|---|---|---|---|---|---|
| Centipède | centre dense | calme | 78,6 % ; 0 | 83,9 % ; 0 | **83,9 % ; 0** | — |
| Centipède | centre dense | agitée | 78,3 % ; 0 | 83,8 % ; 0 | **83,8 % ; 0** | — |
| Centipède | centre dense | `base-saute` | 78,6 % ; 5708 | 86,2 % ; 0 | **86,8 % ; 0** | — |
| Centipède | bord côtier | calme | 77,1 % ; 120 | 77,1 % ; 120 | **77,1 % ; 120** | — |
| Centipède | bord côtier | agitée | 14,3 % ; 0 | 14,3 % ; 0 | **14,3 % ; 0** | — |
| Centipède | bord côtier | `base-saute` | 77,1 % ; 5746 | 86,2 % ; 120 | **84,4 % ; 120** | — |
| Centipède | trou | calme | 16,3 % ; 0 | 16,3 % ; 0 | **0,0 % ; 0** | 0,0 % ; 0 |
| Centipède | trou | agitée | 0,1 % ; 9 | 0,1 % ; 9 | **0,0 % ; 0** | 0,0 % ; 0 |
| Centipède | trou | `base-saute` | 17,7 % ; 799 | 27,9 % ; 3 | **0,0 % ; 0** | 33,3 % ; 474 |
| M³G | centre dense | calme | 79,0 % ; 0 | 80,5 % ; 0 | **80,5 % ; 0** | — |
| M³G | centre dense | agitée | 78,2 % ; 0 | 80,3 % ; 0 | **80,3 % ; 0** | — |
| M³G | centre dense | `base-saute` | 79,0 % ; 5892 | 81,8 % ; 0 | **81,8 % ; 0** | — |
| M³G | bord côtier | calme | 76,7 % ; 86 | 76,7 % ; 86 | **75,4 % ; 2** | — |
| M³G | bord côtier | agitée | 66,9 % ; 69 | 66,9 % ; 69 | **66,9 % ; 69** | — |
| M³G | bord côtier | `base-saute` | 77,4 % ; 3901 | 86,3 % ; 86 | **79,1 % ; 0** | — |
| M³G | trou | calme | 57,3 % ; 103 | 82,6 % ; 0 | **82,6 % ; 0** | 82,6 % ; 0 |
| M³G | trou | agitée | 0,1 % ; 0 | 25,6 % ; 60 | **25,6 % ; 60** | 25,6 % ; 60 |
| M³G | trou | `base-saute` | 57,2 % ; 4471 | 83,6 % ; 0 | **83,9 % ; 0** | 83,9 % ; 0 |

À lire :

- *Centres denses* : rien ne change (un peu mieux quand une base saute).
- *Bord côtier des stations officielles* (base la plus proche à 16 km, 222° d'azimut sans base) :
  le plan en extrapolation sert (gain 0,23). Par temps calme, 86 fausses fixations → 2 ; quand la
  base la plus proche saute, 86 → 0.
- *Bord côtier de Centipède* (base la plus proche à 13 km, 182° sans base) : l'extrapolation y
  est trop lointaine pour la géométrie des bases (gain 0,67 à 0,72, limite 0,40) ; le rover garde
  la base seule et ses 120 fausses fixations, comme avant.
- *Trou de Centipède* (base la plus proche à 65 km) : plus aucune époque fixée, plus aucune
  fausse fixation (9 et 3 avant) : c'est le droit de ne pas servir. Le plan sans limite n'y sert
  pas par temps calme (le triangle du rover est complet, c'est la station virtuelle ordinaire qui
  est refusée) et y est mauvais quand une base saute (§ 6.5).
- *Trou des stations officielles* (base la plus proche à 42 km) : inchangé ; ses 60 fausses
  fixations par atmosphère agitée viennent de la station virtuelle du triangle, pas du plan
  (§ 6.12).

**Défaut trouvé sur le site « bord côtier » de Centipède, et corrigé.** Quand la base la plus
proche de ce rover saute et se fait écarter, le rover se retrouve hors de l'enveloppe des bases
qui restent. Le code décidait « hors du réseau » seulement aux époques où le service VRS était
interrogé (toutes les 10 s en repli) ; entre deux, le plan repassait par le chemin « triangle
incomplet », sans les contrôles du bord. Le rover alternait d'une époque à l'autre entre le plan
et aucune correction : 25 % d'époques fixées au lieu de 86 %, 1 200 époques sans correction.
Correction : « hors du réseau » est maintenant un état **géométrique**, recalculé à chaque
époque (§ 6.6). Le plan n'y sert qu'avec les contrôles du bord, et un plan refusé rend la base
seule tout de suite : 84,4 % d'époques fixées, les mêmes 120 fausses fixations que la base
seule. Ce défaut n'existait que hors du réseau : des passages du banc, un trou et une frontière
rejoués après la correction sont identiques au bit près.

### 6.8 Aux frontières des régimes

*Frontière de 50 km.* Réseau troué de 86 km, deux rovers à 49,65 et 51,0 km de la base la plus
proche, trois graines :

| Atmosphère | Rover à 49,65 km : base seule | VBS+ livré | Plan sans limite | Rover à 51,0 km : base seule | VBS+ livré | Plan sans limite |
|---|---|---|---|---|---|---|
| Calme | 33,2 % ; 0 | **85,1 % ; 0** | 83,7 % ; 0 | 36,0 % ; 13 | **0,0 % ; 0** | 85,5 % ; 0 |
| Front | 0,1 % ; 6 | **3,6 % ; 6** | 3,6 % ; 6 | 1,6 % ; 0 | **0,0 % ; 0** | 5,2 % ; 0 |
| Agitée | 1,0 % ; 0 | **1,0 % ; 0** | 1,0 % ; 0 | 0,7 % ; 0 | **0,0 % ; 0** | 0,0 % ; 0 |

Avec les réglages livrés, la frontière est franche, et voulue : à 49,65 km le plan sert (85 %
d'époques fixées par temps calme, sans redémarrage du rover), à 51 km le rover n'a plus que le
code. Aucune fausse fixation de plus de part et d'autre.

*Frontière de 15 km.* Réseau de 60 km, rovers à 14 et 16 km : aucune règle ne change à 15 km
(§ 5.3), et rien ne change dans les mesures (calme : 83,3 % et 87,2 % ; front : 82,7 % et
87,0 % ; agitée : 63,7 % et 64,2 % ; aucune fausse fixation).

*Rover qui roule à travers une frontière* : non mesuré (les rovers du banc sont immobiles).

### 6.9 Station témoin par base, remesurée

La partie 2 (§ 5.4) avait laissé la station témoin par base « non retenue », en notant que le
troisième régime changerait le prix d'une exclusion. Remesuré sur les 99 passages, mêmes
réglages (station témoin à 5 km de la base centrale, moyenne sur deux minutes) :

| | Sans témoin (livré) | Témoin par base |
|---|---|---|
| Fausses fixations, total | **616** | 885 |
| `bas` | 89,9 % ; 14 | 86,4 % ; **11** |
| `signal-faux` | 52,1 % ; 216 | 50,6 % ; **488** |
| Autres scénarios | — | inchangés |

Le prix dans `bas` a bien disparu (61 fausses fixations en partie 2, 11 ici : les rovers ne
retombent plus sur une base seule lointaine). Mais `signal-faux` empire toujours : six passages
sur neuf ont plus de fausses fixations. Le verdict de la station témoin y est juste (la base a
un signal faux) ; c'est ce qui suit l'exclusion qui fait des fausses fixations, sur le plan des
bases restantes. **Toujours non retenu par défaut.** La cause reste à établir ; c'est le même
symptôme que `saut-signal` (§ 2.10).

### 6.10 Les 99 passages avec les réglages livrés

Taux d'époques fixées ; fausses fixations. Aucun passage, et aucune tranche d'un passage, n'a plus de fausses
fixations qu'en partie 2.

| Scénario | VRS actuel | VBS+ partie 2 | **VBS+ livré (partie 3)** | Redémarrages du rover : avant → après | Époques sans correction : avant → après |
|---|---|---|---|---|---|
| `calme` | 85,9 % ; 0 | 85,9 % ; 0 | **85,9 % ; 0** | 0 → 0 | 0 → 0 |
| `agitee` | 57,1 % ; 675 | 49,6 % ; 6 | **49,5 % ; 6** | 42 → 42 | 46 → 46 |
| `gradient` | 83,3 % ; 4 | 83,3 % ; 4 | **83,3 % ; 4** | 0 → 0 | 0 → 0 |
| `base-saute` | 62,3 % ; 47159 | 64,7 % ; 64 | **57,8 % ; 0** | 0 → 0 | 36 → 40 |
| `derive` | 75,8 % ; 50597 | 63,7 % ; 64 | **57,0 % ; 0** | 39 → 39 | 36 → 40 |
| `horloge-sat` | 85,9 % ; 0 | 85,9 % ; 0 | **85,9 % ; 0** | 0 → 0 | 0 → 0 |
| `multitrajet` | 58,6 % ; 319 | 59,8 % ; 276 | **59,8 % ; 276** | 79 → 79 | 46 → 46 |
| `bas` | 89,9 % ; 14 | 89,9 % ; 14 | **89,9 % ; 14** | 0 → 0 | 0 → 0 |
| `coupure` | 70,7 % ; 1 | 77,4 % ; 1 | **75,6 % ; 1** | 108 → 108 | 72 → 72 |
| `saut-signal` | 83,0 % ; 99 | 83,0 % ; 99 | **83,0 % ; 99** | 0 → 0 | 0 → 0 |
| `signal-faux` | 52,1 % ; 216 | 52,1 % ; 216 | **52,1 % ; 216** | 0 → 0 | 0 → 0 |
| **Total des fausses fixations** | 99084 | 744 | **616** | | |

| Tranche | VRS actuel | VBS+ partie 2 | **VBS+ livré (partie 3)** |
|---|---|---|---|
| 0–5 km | 74,3 % ; 19651 | 73,6 % ; 126 | **71,3 % ; 18** |
| 5–10 km | 79,1 % ; 20864 | 77,9 % ; 132 | **75,7 % ; 132** |
| 10–15 km | 76,1 % ; 7134 | 80,4 % ; 19 | **80,4 % ; 19** |
| 15–20 km | 75,2 % ; 15077 | 77,9 % ; 105 | **78,0 % ; 105** |
| 20–30 km | 68,6 % ; 14400 | 66,1 % ; 132 | **65,5 % ; 132** |
| 30–40 km | 74,8 % ; 12159 | 74,1 % ; 61 | **73,2 % ; 49** |
| 40–50 km | 65,7 % ; 5541 | 60,8 % ; 104 | **58,6 % ; 96** |
| 50–75 km | 65,2 % ; 4258 | 59,6 % ; 65 | **55,1 % ; 65** |

### 6.11 Régimes livrés

| Situation du rover | Ce qu'il reçoit | D'où vient la règle |
|---|---|---|
| Dans un triangle sain, champ pas trop courbe | station virtuelle interpolée, ancrée sur le sommet le plus proche, au niveau commun | étape 2, § 4 |
| Un sommet muet ou écarté, ou pas de triangle (trou), une base restante à moins de 50 km | station virtuelle sur le plan des bases restantes, même position, sans saut de phase ; refusée si le pire satellite s'écarte du plan de plus de 8 cm | § 4.4, § 6.3 |
| Hors du réseau (plus de 180° d'azimut sans base utilisable), une base à moins de 50 km | le même plan, en extrapolation : gain au plus 0,40, courbure au point au plus 3 cm par satellite, satellite médian à moins de 2 cm du plan, 10 minutes d'attente après un refus pour courbure | § 6.6 |
| Rien de ce qui précède, une base qui parle à moins de 5 km | proximité : cette base, vue de la position du rover (troposphère du point comprise) | § 5.2 |
| Rien de ce qui précède, une base à moins de 50 km | mode dégradé annoncé : la base seule la plus proche (le rover repart) | § 2.11 b |
| Rien de ce qui précède, base la plus proche à plus de 50 km | **le code seul** : pas de solution fixée | § 6.4 |

### 6.12 Limites

- Simulation, rovers immobiles, un seul modèle de rover.
- Trois graines par cas pour les trous, les bords et les sites réels (neuf pour les 99 passages
  du banc) : une fausse fixation rare peut échapper à cet échantillon. Le plan sans limite en est
  l'exemple : conforme, passage par passage, sur 126 passages simulés ; mauvais sur un site réel.
- **Au-delà de 50 km, les réglages livrés ne font plus fixer personne** quand il n'y a pas de
  triangle sain : c'est le choix de l'intégrité. Le plan sans limite ferait fixer (plus de 80 %
  par temps calme), au prix mesuré au § 6.5.
- **Atmosphère troublée** (front, agitée) dans un trou de 60 km ou plus, ou hors du réseau : les
  gardes refusent le plan, et le rover n'a que la base seule (à moins de 50 km) ou le code. Le
  VBS+ ne fait pas mieux que la base seule dans ces cas ; il ne fait pas pire.
- La base seule à moins de 50 km garde ses fausses fixations propres (106 au bord d'un réseau de
  30 km par atmosphère agitée, 120 au bord côtier de Centipède par temps calme) : le VBS+ les
  laisse telles quelles. Les retirer demanderait d'étendre le droit de ne pas servir en dessous
  de 50 km, au prix de la disponibilité : non mesuré.
- Au bord d'un réseau de 60 km par temps calme, la garde durcie renvoie le rover sur la base
  seule une partie du temps (72 fausses fixations restantes sur 133) : le second critère, jugé
  sur un champ presque plan, se déclenche trop tôt. À affiner.
- Le site réel « trou » des stations officielles par atmosphère agitée garde 60 fausses
  fixations que la base seule n'a pas : elles viennent de la station virtuelle du triangle
  (bases à 42–65 km), sous le seuil de la garde de courbure. Déjà présent en partie 2 ; non
  traité ici.
- Le contour de la France et les sites types sont ceux du § 3 (positions arrondies à 0,01°).

### 6.14 Correction apportée par la partie 4

Le plan des bases de ce § 6 avait un défaut sur terrain en relief, trouvé et corrigé à la partie
suivante (§ 7.6). Sur terrain plat, donc pour tous les chiffres de ce § 6, la correction ne change
aucun compte de fausses fixations et déplace les taux d'époques fixées de −0,1 à +1,3 point.

### 6.13 Une erreur de mesure, trouvée et corrigée en cours de partie

Les premières campagnes de cette partie ont tourné avec un binaire que je croyais être celui de
la garde à deux critères, et qui était en réalité le binaire d'avant (une copie de dossier ratée
de ma part : le nouveau binaire s'est rangé dans un sous-dossier de l'ancien). L'écart s'est vu
quand le trou de 60 km sur un front est passé de 32,5 % à 7,0 % d'époques fixées entre deux
campagnes censées être identiques. Conséquences :

- c'est cette erreur qui a montré que le second critère de la garde coûtait cher sans rien
  retirer (§ 6.3) : sans elle, il serait resté dans les réglages livrés ;
- toutes les campagnes ont été rejouées avec le binaire final ; chaque chiffre de ce § 6 vient
  du code livré dans ce commit (vérifié : le code du commit, recompilé, redonne au bit près cinq
  passages tirés des campagnes : un bord, un trou, deux passages du banc, un site réel) ;
- les binaires de mesure sont maintenant copiés dans un dossier vidé d'abord.

## 7. Étape 3, partie 4 : septième piste — le modèle d'atmosphère de la station virtuelle

Mesuré le 21/11/2026, en simulation. Code : `src/vp_tropo.c` (terme d'altitude), `src/vp_krigeage.c`
(krigeage à dérive plane), `src/vp_fabrique.c` (modèle d'atmosphère des fabrications ; plan ajusté
sur le reste au modèle troposphérique), `banc/` (relief, humidité non uniforme).

### 7.1 En bref

- **Un défaut du plan des bases sur terrain en relief, trouvé et corrigé** (retenu, c'est le
  résultat principal de cette partie). La partie 3 n'avait été mesurée que sur terrain plat.
  Avec 800 m de relief entre les bases, quand une base se tait ou est écartée, le plan des bases
  restantes faisait **1 038, 371 et 1 215 fausses fixations** (trois scénarios, trois heures
  chacun) ; dans le scénario de coupure, le VRS actuel n'en fait aucune et la base seule une. Cause : le plan
  s'ajustait sur le retard troposphérique total, et le modèle lui-même n'est pas un plan entre des
  bases à des altitudes différentes. Corrigé (le plan s'ajuste sur le **reste** au modèle) :
  **0, 2 et 0**. Sur terrain plat : 189 passages rejoués (les 99 du banc, 36 trous et bords, 54 sites réels), aucun passage ni aucune tranche n'a plus de fausses fixations, les totaux sont inchangés.
- **Terme d'altitude de la troposphère** (mesuré, prêt, **éteint par défaut : décision
  demandée**). Entre des bases à des altitudes différentes, ce qui reste de la troposphère une
  fois le modèle retiré dépend de l'altitude ; l'interpolation horizontale le prend pour une pente.
  Le module en estime une seule grandeur pour tout le réseau (millimètres de retard zénithal par
  kilomètre d'altitude) et la remet au point du rover. Avec 800 m de relief : erreur de hauteur de
  24–38 mm → **19 mm** (le niveau d'un terrain plat), 2 points d'époques fixées de plus, 30
  fausses fixations → 7 sur 54 passages. Mais **un passage en a une de plus** (une seule époque, à
  10,01 cm en hauteur au lieu de 8,7 cm) : la règle de la mission n'est pas tenue à la lettre.
  Sans relief, le terme ne s'estime pas et ne change rien, au bit près.
- **Krigeage** (interpolation par covariance spatiale ; complément 2, piste 4) : **mesuré, non
  retenu**. À la place du triangle : 616 → 556 fausses fixations au total, mais 17 passages sur 99
  en ont davantage (`bas` 14 → 38). Dans le plan des bases seulement : aucune différence
  mesurable.
- **Surface ionosphérique régionale** (polynôme sur les points de percée) : **mesurée, non
  retenue**. À l'échelle de nos réseaux (60 à 240 km), elle n'apporte rien de plus que
  l'interpolation par satellite, et seule elle est cinq fois pire sur un front.
- **Gradients troposphériques horizontaux** : rien à ajouter. L'interpolation par satellite les
  suit déjà (humidité quatre fois plus pentue : mêmes taux, même hauteur, aucune fausse fixation ;
  la base seule en fait 179). Une **cellule humide plus petite que la maille** n'est pas vue par
  le réseau : aucune fausse fixation, mais la hauteur se dégrade (41 mm) ; c'est une limite.
- **Atmosphère agitée** (onde de 150 km de longueur) : **aucune** méthode d'interpolation ne suit
  le champ quand les bases sont à 60 km ou plus. Seules les gardes (ne pas servir) protègent.
- **PPP-RTK** : pas de comparaison possible ici (pas de moteur PPP-RTK dans ce dossier).

### 7.2 Deux niveaux de mesure

1. **Hors banc**, pour trier les méthodes : la vérité du simulateur (ionosphère et troposphère de
   chaque base et du rover, par satellite), plus un bruit de mesure par base et par satellite
   (5 mm pour l'ionosphère, 3 mm pour la troposphère). On calcule ce que chaque méthode prédit au
   point du rover et on compare à la vérité, en double différence (ce qui est commun à tous les
   satellites n'est pas une erreur pour le rover). C'est rapide et cela isole la méthode ; cela
   ne dit pas ce que fait le rover.
2. **Au banc**, pour décider : la méthode est branchée dans la fabrication, et jugée comme tout
   le reste (époques fixées, fausses fixations, passage par passage).

Nouvelles scènes du banc (éteintes par défaut) : `--relief M` (les sept bases entre 150 m et
150 m + M), `--relief-rover M` (rover plus haut que la base centrale), `--humide F` (pente de
l'humidité multipliée par F, et pente en azimut), `--bosse-humide M` (cellule humide : M mètres de
retard zénithal de plus, rayon d'une demi-maille).

### 7.3 Ionosphère : quelle interpolation ? (hors banc)

Erreur de l'ionosphère interpolée au point du rover, 95e centile, en millimètres sur la première
fréquence ; une heure, un satellite sur 30 s, élévation de plus de 10° :

| Cas | Atmosphère | Base la plus proche | Plan par les trois bases les plus proches | Plan sur toutes les bases | Surface du second degré | **Krigeage à dérive plane** | Surface régionale seule | Surface régionale + plan |
|---|---|---|---|---|---|---|---|---|
| Dans un triangle, réseau de 60 km (rover au centre du triangle) | calme | 39 | 8 | 9 | 5 | **7** | 5 | 9 |
| Dans un triangle, réseau de 60 km (rover au centre du triangle) | front | 154 | 15 | 17 | 7 | **11** | 40 | 17 |
| Dans un triangle, réseau de 60 km (rover au centre du triangle) | agitée | 266 | 66 | 57 | 57 | **57** | 214 | 57 |
| Dans un triangle, 95 km | calme | 61 | 7 | 9 | 5 | **6** | 7 | 9 |
| Dans un triangle, 95 km | front | 241 | 26 | 41 | 12 | **19** | 73 | 41 |
| Dans un triangle, 95 km | agitée | 387 | 147 | 147 | 170 | **148** | 310 | 147 |
| Dans un triangle, 120 km | calme | 78 | 8 | 9 | 5 | **7** | 10 | 9 |
| Dans un triangle, 120 km | front | 310 | 28 | 43 | 22 | **27** | 113 | 43 |
| Dans un triangle, 120 km | agitée | 472 | 207 | 218 | 249 | **217** | 367 | 217 |
| Dans un trou, anneau de 60 km | calme | 76 | 17 | 8 | — | **8** | 11 | 8 |
| Dans un trou, anneau de 60 km | front | 251 | 51 | 30 | — | **31** | 62 | 31 |
| Dans un trou, anneau de 60 km | agitée | 316 | 68 | 120 | — | **139** | 211 | 120 |
| Dans un trou, anneau de 95 km | calme | 125 | 19 | 8 | — | **8** | 18 | 8 |
| Dans un trou, anneau de 95 km | front | 416 | 150 | 64 | — | **58** | 88 | 63 |
| Dans un trou, anneau de 95 km | agitée | 502 | 143 | 223 | — | **239** | 335 | 222 |
| Hors du réseau, 30 km (10 km du bord) | calme | 34 | 8 | 8 | 10 | **8** | 6 | 8 |
| Hors du réseau, 30 km (10 km du bord) | front | 114 | 10 | 12 | 10 | **9** | 33 | 12 |
| Hors du réseau, 30 km (10 km du bord) | agitée | 122 | 41 | 91 | 30 | **41** | 81 | 91 |
| Hors du réseau, 60 km (20 km du bord) | calme | 59 | 8 | 8 | 10 | **8** | 7 | 8 |
| Hors du réseau, 60 km (20 km du bord) | front | 207 | 54 | 62 | 30 | **40** | 128 | 62 |
| Hors du réseau, 60 km (20 km du bord) | agitée | 210 | 140 | 249 | 174 | **140** | 137 | 249 |

À lire :

- **Temps calme** : toutes les méthodes sont sous le centimètre. Rien à gagner.
- **Front** (bosse de 40 km de rayon qui traverse le réseau) : dans un triangle, la surface du
  second degré et le krigeage font mieux que le plan (7 et 11 mm contre 15 à 17 mm à 60 km ; 12 et
  19 contre 26 à 41 à 95 km). Hors du réseau, le plan sur **toutes** les bases est le plus mauvais
  choix (les bases de l'autre côté du réseau imposent une pente qui n'est pas celle du bord) ; le
  plan par les trois bases les plus proches ou le krigeage font mieux.
- **Atmosphère agitée** (onde de 150 km) : 6 cm d'erreur à 60 km de maille, 15 cm à 95 km, 21 cm
  à 120 km, **quelle que soit la méthode**. Le champ change plus vite que les bases ne
  l'échantillonnent. Aucun modèle spatial ne remplace ici la garde de courbure.
- **Surface régionale** (ionosphère verticale en polynôme des points de percée, tous satellites
  ensemble, premier degré ; le second degré ne change rien) : seule, 40 à 370 mm dès que
  l'atmosphère bouge ; ajoutée au plan par satellite, elle redonne exactement le plan. À cette
  échelle, chaque satellite interpolé séparément **est** déjà la surface locale. **Mesurée, non
  retenue.**

Variogramme du krigeage : modèle en puissance, γ(h) = h^1,9, avec dérive plane. Essayés aussi :
exposants 1,0 et 1,5 (moins bons sur un front : 15 et 12 mm au lieu de 11), pépite (moins bon),
sans dérive (semblable).

### 7.4 Krigeage au banc : mesuré, non retenu

Deux branchements (`src/vp_krigeage.c`, essais `tests/t_krigeage.c`) :

**À la place du triangle** (`--krigeage-partout` : toutes les bases qui parlent, au lieu des
trois sommets), 99 passages :

| | Livré (triangle) | Krigeage sur toutes les bases |
|---|---|---|
| Fausses fixations, total | **616** | 556 |
| `gradient` | 83,3 % ; 4 | 83,2 % ; **1** |
| `agitee` | 49,5 % ; 6 | 51,5 % ; 8 |
| `bas` | 89,9 % ; 14 | 87,2 % ; **38** |
| `multitrajet` | 59,8 % ; 276 | 53,6 % ; 250 |
| `signal-faux` | 52,1 % ; 216 | 51,8 % ; 170 |
| Passages avec plus de fausses fixations | — | **17 sur 99** (`bas` 5, `multitrajet` 4, `signal-faux` 6, `agitee` 1, `saut-signal` 1) |

Le total baisse, mais la règle n'est pas tenue : 17 passages ont plus de fausses fixations, et
`multitrajet` perd 6 points d'époques fixées. Le krigeage fait entrer **toutes** les bases dans la
station virtuelle de chaque rover : un défaut d'une base (multitrajet, signal faux) atteint alors
des rovers que le triangle en protégeait. Ce que l'essai hors banc ne voyait pas : il n'avait
qu'un bruit sans défaut.

**Dans le plan des bases seulement** (`--krigeage` : trous, bord, base manquante), trous et bords,
36 passages : aucun passage n'a plus de fausses fixations, et aucun n'en a moins ; les taux
d'époques fixées bougent de moins d'un point (trou de 60 km, calme : 85,1 % → 84,6 % ; bord de
30 km, calme : 79,7 % → 80,2 %). Les gardes refusent le plan précisément quand le champ n'est
plus plan, c'est-à-dire quand le krigeage ferait une différence. Non mesuré sur les 99 passages
ni sur les sites réels (campagne arrêtée, faute de gain à attendre).

**Mesuré, non retenu.** Le module et ses essais restent (options du banc). Il redeviendra utile
si les gardes sont un jour relâchées, ou avec des réseaux plus denses que la perturbation.

### 7.5 Troposphère et relief

**Hors banc** (95e centile de l'erreur de troposphère au point du rover, en millimètres ; réseau
de 60 km, temps calme) :

| Cas | Base la plus proche | Plan par satellite (ce que fait la station virtuelle) | Reste zénithal + altitude | **Altitude retirée, puis plan par satellite** |
|---|---|---|---|---|
| Terrain plat | 9 | 3 | 7 | **3** |
| Relief de 800 m entre les bases, rover en bas | 9 | 33 à 44 | 7 | **3** |
| Relief, rover 600 m plus haut | 51 | 14 à 26 | 7 | **3** |
| Humidité quatre fois plus pentue | 129 | 4 à 9 | 9 | **3** |
| Cellule humide de 3 cm, plus petite que la maille | 69 | 74 à 83 | 81 | **83** |

**Le terme d'altitude** (`src/vp_tropo.c`). Pour chaque base, le reste zénithal par rapport à une
base de référence vient de tous ses satellites (régression sur la fonction de projection
humide) ; la pente avec l'altitude vient de toutes les bases (moindres carrés sur est, nord,
altitude). Une époque seule est bruitée (6 mm/km) : le banc lisse sur cinq minutes. Dans le
simulateur : −26 mm de retard zénithal par kilomètre d'altitude, stable (de −29 à −23). Il faut au
moins cinq bases et 100 m d'écart d'altitude ; sinon rien n'est estimé. La part d'altitude est
retirée des bases avant l'interpolation horizontale et remise au point du rover, à son altitude
(triangle, plan et proximité).

**Au banc**, relief de 800 m, trois réseaux, trois atmosphères, trois graines (54 passages par
colonne) ; taux d'époques fixées ; fausses fixations ; erreur de hauteur (moyenne quadratique) :

| Rover | Atmosphère | Réseau | VRS actuel | VBS+ sans le terme | Hauteur | **VBS+ avec le terme** | **Hauteur** |
|---|---|---|---|---|---|---|---|
| à l'altitude de la base centrale | calme | 30 km | 85,4 % ; 0 | 85,4 % ; 0 | 24,4 mm | **85,2 % ; 0** | **18,9 mm** |
| à l'altitude de la base centrale | calme | 60 km | 87,6 % ; 0 | 87,6 % ; 0 | 23,3 mm | **87,6 % ; 0** | **18,8 mm** |
| à l'altitude de la base centrale | calme | 95 km | 84,6 % ; 0 | 84,6 % ; 0 | 25,8 mm | **84,8 % ; 0** | **19,1 mm** |
| à l'altitude de la base centrale | front | 30 km | 85,3 % ; 0 | 85,3 % ; 0 | 24,1 mm | **85,1 % ; 0** | **18,9 mm** |
| à l'altitude de la base centrale | front | 60 km | 87,0 % ; 0 | 87,0 % ; 0 | 22,6 mm | **86,9 % ; 0** | **18,7 mm** |
| à l'altitude de la base centrale | front | 95 km | 77,4 % ; 13 | 77,4 % ; 13 | 25,2 mm | **77,1 % ; 1** | **19,2 mm** |
| à l'altitude de la base centrale | agitée | 30 km | 84,4 % ; 0 | 84,4 % ; 0 | 24,6 mm | **84,4 % ; 0** | **19,1 mm** |
| à l'altitude de la base centrale | agitée | 60 km | 70,4 % ; 0 | 61,5 % ; 0 | 25,4 mm | **61,7 % ; 0** | **22,3 mm** |
| à l'altitude de la base centrale | agitée | 95 km | 13,1 % ; 783 | 0,0 % ; 6 | 176,1 mm | **0,0 % ; 6** | **176,1 mm** |
| 600 m plus haut | calme | 30 km | 82,8 % ; 0 | 82,8 % ; 0 | 33,1 mm | **85,1 % ; 0** | **18,8 mm** |
| 600 m plus haut | calme | 60 km | 85,3 % ; 0 | 85,3 % ; 0 | 34,4 mm | **87,6 % ; 0** | **18,7 mm** |
| 600 m plus haut | calme | 95 km | 82,8 % ; 0 | 82,8 % ; 0 | 30,7 mm | **85,0 % ; 0** | **19,0 mm** |
| 600 m plus haut | front | 30 km | 82,8 % ; 0 | 82,8 % ; 0 | 33,4 mm | **85,0 % ; 0** | **18,8 mm** |
| 600 m plus haut | front | 60 km | 84,7 % ; 1 | 84,7 % ; 1 | 35,3 mm | **87,0 % ; 0** | **18,9 mm** |
| 600 m plus haut | front | 95 km | 76,9 % ; 2 | 76,9 % ; 2 | 32,4 mm | **78,5 % ; 0** | **19,5 mm** |
| 600 m plus haut | agitée | 30 km | 82,0 % ; 0 | 82,0 % ; 0 | 33,1 mm | **84,3 % ; 0** | **19,0 mm** |
| 600 m plus haut | agitée | 60 km | 69,3 % ; 29 | 60,6 % ; 8 | 37,9 mm | **61,7 % ; 0** | **22,2 mm** |
| 600 m plus haut | agitée | 95 km | 13,3 % ; 670 | 0,0 % ; 0 | 25,5 mm | **0,0 % ; 0** | **25,5 mm** |

- La hauteur revient au niveau d'un terrain plat (19 mm).
- Fausses fixations : 30 → 7 au total. **Un passage en a une de plus** (`gradient`, 95 km, graine
  2, rover à 53 km) : une seule époque, juste après un départ à froid, à **10,01 cm** en hauteur
  avec le terme et 8,66 cm sans. Le seuil d'une fausse fixation est à 10 cm.
- Terrain plat : rien n'est estimé, les résultats sont identiques au bit près (vérifié sur
  sept passages).

**Réglage : éteint par défaut (`--altitude`), parce que la règle n'est pas tenue à la lettre.**
Mon avis est qu'il faut l'allumer : c'est le seul cas de toute la mission où l'écart à la règle
tient à un dixième de millimètre sur une époque. La décision vous revient.

### 7.6 Le défaut du plan des bases sur relief

Trouvé en rejouant les pannes de base sur relief (réseau de 60 km, relief de 800 m, rover 600 m
plus haut ; trois graines) :

| Scénario | Base seule | VRS actuel | VBS+ partie 3 | **Plan corrigé** | Hauteur | **Plan corrigé et terme d'altitude** | Hauteur |
|---|---|---|---|---|---|---|---|
| `base-saute` | 76,6 % ; 29063 | 59,3 % ; 16331 | 53,4 % ; 1038 | **61,1 % ; 0** | 28,8 mm | **62,8 % ; 0** | 18,5 mm |
| `derive` | 76,6 % ; 23299 | 75,9 % ; 20197 | 45,5 % ; 371 | **59,7 % ; 2** | 29,9 mm | **61,3 % ; 0** | 20,3 mm |
| `coupure` | 66,1 % ; 1 | 69,6 % ; 0 | 75,3 % ; 1215 | **78,6 % ; 0** | 31,2 mm | **79,7 % ; 0** | 22,5 mm |

**Cause.** Le plan des bases restantes (§ 4.4, § 6.3) s'ajustait sur le retard non dispersif
**total** de chaque base par rapport à l'ancre, modèle troposphérique compris, puis retirait au
point la part du modèle que le plan avait portée. C'est exact en arithmétique. Mais les contrôles
du plan (écart d'une base au plan, 5 cm) regardaient ce total : entre deux bases à 800 m d'écart
d'altitude, le modèle seul diffère de 20 cm au zénith. Le contrôle y voyait une faute, retirait
des bases, puis fabriquait sur ce qui restait.

**Correction.** Le plan s'ajuste sur le **reste** au modèle ; le modèle se remet exactement au
point (modèle au point moins modèle à l'ancre). Essai :
`la_pente_d_altitude_se_mesure_avec_du_relief_et_pas_sans` (le plan sur relief n'écarte plus de
satellite et s'accorde avec le triangle).

**Sur terrain plat**, le modèle entre bases est presque un plan : la correction ne change presque
rien. Rejoué en entier : les 99 passages du banc (616 fausses fixations avant et après), les 36 passages des trous et des bords (207 et 207), les 54 passages des sites réels (371 et 371). Aucun passage, aucune tranche d'un passage n'a plus de fausses fixations ; 139 passages sur 189 sont identiques au bit près, les autres bougent de −0,1 à +1,3 point d'époques fixées. Les tableaux du § 6 restent donc valables à cette marge près.

Ce défaut était dans le code livré aux parties 1, 2 et 3 (le plan des bases date de la partie
1) ; aucune mesure n'avait été faite sur relief.

### 7.7 Gradients humides, cellule humide

Réseau de 60 km, temps calme, trois graines :

| Scène | Base seule | VRS actuel | **VBS+** | Hauteur VBS+ |
|---|---|---|---|---|
| Terrain plat, humidité du simulateur (référence) | 78,1 % ; 0 | — | **87,3 % ; 0** | 18,7 mm |
| Humidité quatre fois plus pentue, pente en azimut | 71,2 % ; 179 | 85,3 % ; 36 | **87,3 % ; 0** | 18,7 mm |
| Cellule humide de 3 cm sur les rovers | 76,8 % ; 8 | 85,8 % ; 0 | **85,8 % ; 0** | 41,0 mm |
| Humidité ×4, relief de 800 m, rover 600 m plus haut, terme d'altitude | 76,7 % ; 5 | 85,8 % ; 0 | **88,2 % ; 0** | 20,5 mm |

- Une pente d'humidité, même forte, est un plan : l'interpolation par satellite la suit. Pas
  besoin d'un modèle de gradients par station en plus.
- Une cellule humide plus petite que la maille n'est vue d'aucune base : la hauteur des rovers
  qui sont dessous se dégrade (44 à 53 mm de 17 à 34 km), sans fausse fixation dans cet essai.
  Seul un témoin sous la cellule la verrait (station témoin, § 5.4).
- Fonctions de projection : Niell seulement (celle du dépôt). GMF, GPT2/GPT3 et VMF : non
  essayées (VMF interdite : données téléchargées ; les grilles de GPT : licence à vérifier).

### 7.8 PPP-RTK

La mission demande de comparer le VBS+ au PPP-RTK au-delà de 50 km, « probablement la bonne
réponse » dans ce régime. Ce dossier n'a pas de moteur PPP-RTK (c'est la partie 1 de
`note de travail interne`) : **non fait**. Ce que cette partie et la précédente apportent à la
comparaison : au-delà de 50 km d'une base, les réglages livrés ne font plus fixer (§ 6.4), et par
atmosphère agitée aucune interpolation entre bases ne tient à partir de 60 km de maille (§ 7.3).
C'est la place que le PPP-RTK aurait à prendre.

### 7.9 Réglages livrés après cette partie

| Réglage | État |
|---|---|
| Plan des bases ajusté sur le reste au modèle troposphérique | **livré** (correction) |
| Terme d'altitude de la troposphère | prêt, éteint (`--altitude`) : décision demandée |
| Krigeage à la place du triangle | mesuré, non retenu (`--krigeage-partout`) |
| Krigeage dans le plan des bases | mesuré, non retenu (`--krigeage`) |
| Surface ionosphérique régionale | mesurée hors banc, non retenue, non branchée |
| Gradients troposphériques par station | non nécessaires (mesuré) |

### 7.10 Limites

- Simulation. Le relief du banc est un jeu d'altitudes fixes (sept bases entre 150 et 950 m) ;
  l'humidité du simulateur décroît avec l'altitude selon une seule loi (hauteur d'échelle de
  2 000 m), que le modèle de la station virtuelle ne connaît pas : c'est cet écart que le terme
  d'altitude mesure. Une atmosphère réelle a d'autres profils (inversions) ; le terme est une
  pente moyenne, pas un profil.
- Le terme d'altitude n'est pas appliqué à la base seule servie en repli : le rover y reste avec
  son propre modèle.
- La garde de courbure et la veille n'ont pas été remesurées sur relief au-delà des scènes de ce
  paragraphe.
- L'essai hors banc ne contient pas de défaut de base ; c'est ce qui a rendu le krigeage
  meilleur qu'il n'est au banc.
- Le krigeage dans le plan n'a pas été rejoué sur les 99 passages ni sur les sites réels.

## 8. Étape 4 : la sortie — trames RTCM, cadence, journal des métriques

Mesuré le 22/11/2026, en simulation. Code : `vp_sortie` (les trames), `vp_flux` (le lecteur qui les
relit comme un récepteur), `vp_telemetrie` (journal et fichier d'état). Description des messages et
des champs : `docs/vbs-plus/telemetrie.md`.

### 8.1 En bref

- **Jusqu'ici, le rover du banc recevait les structures internes du service.** Il reçoit maintenant
  **les octets RTCM** que le service enverrait, relus par un lecteur indépendant : la position par
  le 1005/1006, les mesures par les MSM7, les sauts de cycle par les seuls temps de verrouillage.
  C'est le **réglage livré** (`--sans-rtcm` rend l'ancien chemin).
- **Sur les 189 passages** (banc, trous et bords, sites réels) : **2 699 706 époques émises, toutes
  relues, aucun défaut de cohérence** (0 mesure sans station, 0 numéro de station mêlé, 0 désaccord
  1005/1006 ou 1033/1008, 0 époque hors grille, répétée, en arrière ou jamais fermée, 0 temps de
  verrouillage non remis à zéro à une nouvelle référence, 0 CRC faux).
- **Le service rendu au rover est le même** : taux d'époques fixées inchangé dans chaque scénario
  (70,60 % en moyenne sur le banc, avant comme après). Les fausses fixations passent de 1 194 à
  1 197 : **une époque de plus dans 6 passages, une de moins dans 3**, les 180 autres identiques.
  Cet écart vient de l'arrondi des mesures dans le MSM7 (§ 8.4) : il ne peut pas être « refusé »,
  le chemin sans trames n'existe pas en service.
- **Un défaut trouvé et corrigé par cette mesure** : quand le service demandait au rover de repartir
  de zéro (base écartée), les trames ne le disaient que par les temps de verrouillage, et le rover
  ne faisait qu'oublier ses entiers. La sortie change maintenant de numéro de station dans ce cas
  (§ 8.3).
- **Trous du flux** : 156 trous sur 2,7 millions d'époques, **jamais plus de 2 s**. Ce sont les
  époques où le service n'a rien de sûr à servir avant de se replier ; rien n'est inventé pour les
  combler. Deux façons de les supprimer ont été mesurées (§ 8.5).

### 8.2 Ce que la sortie garantit

Vérifié par les essais `t_sortie` (9), par le lecteur sur chaque passage, et par le fuzz du lecteur
(près d'un million d'entrées en 30 s, sans diagnostic) :

| Règle | Comment elle est tenue |
|---|---|
| Messages cohérents | 1005, 1006, 1033, 1008 et MSM7 sous un seul numéro de station ; les messages de station précèdent les mesures qui s'y rapportent |
| Une seule convention d'antenne | station virtuelle : `ADVNULLANTENNA  NONE`, hauteur 0, « station non physique » ; base réelle servie en repli : son antenne et sa hauteur à elle |
| Cadence régulière | une époque n'est émise que sur la grille (1 s), jamais deux fois, jamais en arrière ; une époque à plus de 0,5 ms de la grille est omise et comptée, pas recalée |
| Rien d'inventé | quand le service n'a rien à servir, aucun octet ne part ; le trou est compté |
| Messages de station | au début, toutes les 10 s (12 s au plus après un trou), et tout de suite à chaque nouvelle référence |
| Sauts de cycle | un signal continu a un temps de verrouillage qui croît avec le flux ; un saut marqué, un nouveau départ ou une nouvelle référence le remettent à zéro |
| Époque fermée | le dernier MSM de l'époque porte le bit « fin » ; ce qu'un MSM7 ne porte pas (NavIC, signal vide) n'est pas émis |

Débit mesuré : **374 à 600 octets par seconde et par rover** (458 en moyenne sur le banc, pour
environ 34 signaux GPS et Galileo par époque).

### 8.3 Nouveau départ : changer de numéro de station

Quand la veille écarte une base, le rover a pu fixer ses entiers sur des corrections fausses : le
service lui demande de repartir de zéro (étape 3). Dans une trame, deux façons de le dire :

| Façon de le dire | Fausses fixations (99 passages) | Scénario « dérive » : époques fixées | Redémarrages du rover |
|---|---|---|---|
| Chemin sans trames (étapes 1 à 3) | 616 | 56,6 % | 39 |
| Temps de verrouillage remis à zéro seulement (`--sans-id-alterne`) | 619 | **51,8 %** | 18 |
| Temps de verrouillage **et** autre numéro de station (**livré**) | 619 | 56,6 % | 39 |

Avec les seuls temps de verrouillage, le rover d'évaluation oublie ses entiers mais garde le reste
de son état, et fixe moins ensuite (5 points de moins sur ce scénario). Avec un autre numéro de
station (le numéro, ou le numéro plus 1 000, tour à tour), il voit une nouvelle station de
référence et repart vraiment de zéro : le résultat du chemin sans trames est retrouvé.
**Limite** : c'est le comportement du rover d'évaluation du dépôt ; celui d'un récepteur réel
devant un changement de numéro de station reste à essayer sur du matériel.

### 8.4 D'où viennent les époques qui changent

Passage `signal-faux`, réseau de 30 km, graine 3, rejoué des deux façons avec le journal par époque
(`--erreurs`) : sur 14 400 époques-rover, la position ne diffère jamais de plus de **0,4 mm** quand
les deux chemins sont fixés ; **4 époques** changent d'état (fixée ou non), et l'une d'elles devient
une fausse fixation, à 5,12 cm en plan pour un seuil à 5 cm. Le MSM7 arrondit la phase à 0,14 mm
et le code à 0,6 mm : c'est assez pour faire basculer un test de rapport qui était à la limite.

| Campagne | Passages | Fausses fixations sans trames → avec | Passages à +1 | Passages à −1 |
|---|---|---|---|---|
| Banc | 99 | 616 → 619 | 5 | 2 |
| Trous et bords du réseau | 36 | 207 → 206 | 0 | 1 |
| Sites réels | 54 | 371 → 372 | 1 | 0 |

Les nombres par scénario du banc, avec trames, deviennent la référence de la suite : agitée 6,
bas 14, base-saute 0, calme 0, coupure 1, dérive 0, gradient 4, horloge-sat 0, multitrajet 277,
saut-signal 99, signal-faux 218.

### 8.5 Les trous du flux

Un trou est une époque de la grille pour laquelle aucun octet n'est parti. La sortie les compte, le
lecteur les recompte sur les octets : les deux nombres sont toujours égaux.

| Campagne | Époques émises | Trous | Époques manquantes | Trou le plus long |
|---|---|---|---|---|
| Banc (99 passages) | 1 930 240 | 134 | 260 | 2 s |
| Trous et bords du réseau (36) | 526 476 | 12 | 24 | 2 s |
| Sites réels (54) | 242 990 | 10 | 10 | 1 s |

Tous viennent de la même règle (étape 3, reprise du service VRS, #258) : quand la station virtuelle
n'est plus servable et que ni le plan des bases ni la proximité ne la remplacent, le service attend
jusqu'à 3 s avant de replier le rover sur une base seule. Pendant cette attente, il n'envoie rien :
si la station virtuelle revient, le rover n'a pas changé de référence et garde sa fixation. Un
récepteur réel tient sans peine deux secondes sur l'âge de ses corrections ; le rover d'évaluation,
lui, compte ces époques comme non fixées.

Deux façons de supprimer ces trous sont dans le code, éteintes : le repli immédiat sur la base seule
(`--repli-immediat`), et un « pont » de proximité pendant l'attente (`--pont KM`). Mesurées sur les 99
passages, aucune n'est retenue : § 9.3.

### 8.6 Journal des métriques et fichier d'état

Le journal (`--metriques`) reçoit une ligne JSON par événement, et un bilan par rover toutes les
60 s (taux de fix, régime, satellites, écart-type de l'interpolation, débit). Le fichier d'état
(`--etat`) est celui du contrat 22 : tous ses champs d'origine, plus trois objets `vbs_plus`
(à la racine, par base, par rover). Il est réécrit toutes les 10 s par remplacement atomique, en
mode 0640, borné à 4 Mio, sans adresse ni position de rover. Activer le journal ne change aucun
résultat (passage rejoué, fichier de mesures identique au bit près).

Exemple, trois passages du réseau de 30 km (graine 1), événements du journal :

| Scénario | Événements | Ce que dit l'état à la fin (rover à 12,5 km) |
|---|---|---|
| base-saute | 1 pas d'antenne, 1 base écartée, 4 ruptures (une par rover), 8 changements de régime | régime `plan`, motif `BASE`, ancre B2, taux de fix 0,89 ; base B0 `mise_de_cote`, cause « pas » |
| signal-faux | 2 rejets de signal (G09 bande 1, « biais lent »), 1 libération, 4 changements de régime | régime `triangle`, taux de fix 0,50 ; 1 rejet en cours ; 45 désaccords d'entiers comptés |
| coupure | 20 changements de régime (la base centrale se tait deux fois) | régime `triangle` ; 4 changements d'ancre ; aucune rupture |

Essais : `t_telemetrie` (6) : champs du contrat gardés, champs ajoutés, transitions et taux de fix,
rejets qui entrent et sortent, écriture atomique en 0640, borne de 4 Mio.

### 8.7 Réglages livrés après cette étape

| Réglage | État |
|---|---|
| Rover servi par les trames RTCM (`rtcm`) | **livré** |
| Numéro de station changé à chaque nouveau départ (décalage 1 000) | **livré** |
| Messages de station toutes les 10 s, époque omise au-delà de 0,5 ms de la grille | **livré** |
| Nouveau départ par les seuls temps de verrouillage (`--sans-id-alterne`) | mesuré, non retenu (§ 8.3) |
| Repli immédiat, pont de proximité pendant l'attente de 3 s | mesurés, non retenus (§ 9.3) |

### 8.8 Limites

- Tout est prouvé au banc, époque par époque. Le service en continu (connexions des rovers,
  horloge du PC, envoi sur le réseau) n'existe pas en C : le retard d'envoi d'une trame n'est pas
  mesuré, seulement la régularité des horodatages.
- Les bases du simulateur ont toutes des époques exactement sur la seconde : la règle « hors
  grille, donc omise » est prouvée par les essais du module, pas par le banc.
- Le message 1230 (biais GLONASS) n'est pas émis : le banc n'a pas de GLONASS.
- Le changement de numéro de station au nouveau départ n'a pas été essayé sur un récepteur réel.
- Le fichier d'état n'a pas été lu par le hub : il respecte le contrat 22 et ses essais de
  format, mais l'ajout des champs `vbs_plus` au contrat reste à valider par celui qui en a la
  charge.

## 9. Deux pistes de plus, et les trous du flux

Mesuré le 22/11/2026, en simulation, avec la sortie par les trames RTCM (référence : § 8.4).

### 9.1 Réparation rapide d'un saut de cycle sur une base — **retenue**

**L'idée.** Quand la phase d'un signal d'une base saute d'un nombre entier de cycles, le réseau
perdait ce satellite sur cette base le temps de refixer son ambiguïté (environ huit minutes). Or la
position de la base est connue : d'une époque à la suivante, sa phase moins le modèle ne change que
de l'horloge du récepteur, la même pour tous ses signaux, et que les signaux qui n'ont pas sauté
donnent au millimètre. Ce qui reste sur le signal qui a sauté **est** le saut. S'il vaut un entier,
on le retire de la phase, pour cette époque et les suivantes : pour le réseau, il ne s'est rien
passé. (Différence temporelle de phase : sixième piste, § 2 ; ici elle sert à réparer, pas
seulement à voir. Références à vérifier : Blewitt 1990 ; de Lacy, Reguzzoni et Sansò 2012 ;
Banville et Langley 2013.)

Trois précautions, toutes mesurées :

- **Tout ou rien par satellite.** Si l'un des signaux du satellite qui ont sauté ne vaut pas un
  entier, aucun n'est réparé. Un saut de même longueur sur toutes les bandes (un mètre, par
  exemple) n'est pas un saut de cycle ; sans cette règle, la bande qui se trouve par hasard près
  d'un entier (4,095 cycles sur L2 pour un mètre) était « réparée » en laissant 2 cm d'erreur
  (vu par l'essai `le_doppler_voit_un_saut_que_le_reste_ne_voit_pas`).
- **Demi-cycle.** Un reste proche d'un demi-cycle laisse une phase qui n'est plus entière : le
  satellite sort des mesures de cette base, jusqu'à ce qu'un second demi-cycle la ramène à
  l'entier.
- Deux époques séparées de plus de 2,5 s, ou une époque où trop peu de signaux sains donnent
  l'horloge : rien n'est réparé, le saut reste marqué comme avant.

**Résultat sur les 189 passages** (réglage `reparer_sauts`, maintenant activé par défaut) :

| Campagne | Fausses fixations avant → après | Passages avec plus | Passages avec moins |
|---|---|---|---|
| Banc (99) | 619 → **520** | 0 | 8 |
| Trous et bords (36) | 206 → 206 | 0 | 0 |
| Sites réels (54) | 372 → 372 | 0 | 0 |

Aucun passage, aucune tranche de distance d'un passage, n'a une fausse fixation de plus. Tout le
gain est dans le scénario `saut-signal` (un cycle sur un signal de la base centrale, sans drapeau,
quatre fois par passage) : **99 fausses fixations → 0**, et 82,9 % → 85,8 % d'époques fixées, le
niveau du temps calme. **La cause des fausses fixations de ce scénario, non établie jusqu'ici, est
donc le retrait du satellite pendant qu'il se refixe.** Les 180 autres passages sont identiques au
bit près, sauf un (`bas`, 60 km) où une fausse alerte de saut (Melbourne-Wübbena, satellite bas) est
levée : le saut mesuré vaut zéro cycle, le drapeau est retiré, sans effet sur le rover.

**Épreuve plus dure** (`--sauts-cycles 300`) : un saut par base toutes les cinq minutes, sur
n'importe quel satellite au-dessus de 15°, n'importe quelle bande, de ±1 à ±9 cycles, annoncé par
le récepteur une fois sur deux ; 78 sauts par passage, neuf passages par temps calme.

| Scène | Sans réparation | Avec réparation (réglage livré) |
|---|---|---|
| Sauts entiers seulement (702 sauts) | 49,5 à 72,8 % d'époques fixées ; **176 fausses fixations** | **82,9 à 88,4 %** ; **0** ; aucun passage ni tranche n'en a davantage ; 693 sauts réparés |
| Avec un demi-cycle sur cinq, sans drapeau (cas hors contrat d'un récepteur) | 48,3 à 75,7 % ; 26 fausses fixations | 57,1 à 83,8 % ; **3** ; 561 sauts réparés, 125 retraits pour demi-cycle ; **deux passages en ont une de plus** (0 → 1 chacun) |

Avec des sauts entiers, la réparation rend le service du temps calme (85,8 %) et retire toutes les
fausses fixations. Avec des demi-cycles que le récepteur n'annonce pas, elle en retire 23 sur 26,
mais deux passages sur neuf gardent une époque fausse qu'ils n'avaient pas : je le signale, la
cause de ces deux époques n'est pas établie. Les neuf sauts non réparés de la première scène sont
ceux dont l'époque précédente manquait.

**Limites.** Le simulateur ne fait que des sauts entiers ou d'un demi-cycle exact ; un récepteur
réel a d'autres fautes (demi-cycle annoncé par son drapeau, que la veille écarte déjà ; perte
longue ; sauts sur toutes les bandes à la fois). Après une coupure de la base de plus de 2,5 s,
rien n'est réparé. Le seuil « à 0,15 cycle d'un entier » est large devant le reste mesuré
(0,10 cycle au plus sur 1 254 sauts réparés, satellites bas compris) ; il est à resserrer sur données réelles.

### 9.2 Dérive verticale lente : veille de hauteur par le mode commun — **mesurée, non retenue**

**L'idée** (filtrage en mode commun entre stations voisines ; références à vérifier : Wdowinski et
al. 1997 ; Bar-Sever et al. 1998). La veille des liaisons ne voit pas une antenne qui monte
lentement : avec des ambiguïtés flottantes, la hauteur se range dans l'écart troposphérique
(§ 2.11 a). Le module `vp_hauteur` part de ce que le cœur réseau a de plus précis, la part non
dispersive de chaque satellite sur les liaisons aux **ambiguïtés fixées** :

1. sur chaque liaison et à chaque époque, un ajustement lit la hauteur apparente (ce qui varie
   comme le sinus de l'élévation), une horloge par constellation en plus ; l'écart troposphérique
   de la liaison est tenu pour constant (`--hauteur-tropo-tenue`) ou estimé avec ;
2. chaque liaison a sa référence (son niveau des cinq premières minutes, suivi très lentement) ;
3. les écarts des liaisons sont répartis sur les bases, et **chaque base est comparée à la médiane
   des autres** : ce qui bouge de la même façon sur tout le réseau s'en va ;
4. une base dont l'écart lissé (deux minutes) dépasse 4,5 cm pendant 30 s est écartée.

Premières mesures (réseau de 30 km, un passage chacune) :

| Mesure | Écart troposphérique libre | Écart troposphérique tenu |
|---|---|---|
| Bruit par temps calme, écart lissé d'une base immobile | 6 à 10 cm | **1,0 à 1,8 cm** |
| Base centrale qui monte de 12 mm/min (24 cm en tout) | noyée dans le bruit | suivie à 100 % ; seuil de 4,5 cm franchi à **7,3 cm** de déplacement vrai (la veille seule : 22 cm) |

Avec l'écart troposphérique libre, la hauteur et la troposphère ne se séparent pas mieux qu'avant
(c'est le constat du § 2.11 a, retrouvé). Tenu pour constant, le bruit tombe sous 2 cm : c'est le
mode commun qui doit alors protéger des vraies variations de troposphère.

**Dérive et saut en hauteur seule de la base centrale** (144 passages : trois réseaux, trois
graines, un rover, avec et sans la veille de hauteur ; seuil 4,5 cm, écart troposphérique tenu ; la
réparation des sauts n'est pas dans ce binaire) :

| Mouvement vertical | Base écartée par la veille seule, à | Avec la veille de hauteur, à | Fausses fixations sans → avec (9 passages) |
|---|---|---|---|
| Dérive de 1,5 mm/min (3 cm en tout) | jamais | jamais (sous le seuil) | 0 → 0 |
| Dérive de 3 mm/min (6 cm) | jamais | **5,9 à 6,0 cm** | 0 → 0 |
| Dérive de 6 mm/min (12 cm) | 12 cm (à la fin) | **5,9 à 6,5 cm** | 61 → 0 |
| Dérive de 12 mm/min (24 cm) | 20,8 à 22,6 cm | **7,2 à 7,6 cm** | 1 787 → 20 |
| Dérive de 60 mm/min (1,2 m) | 63 à 120 cm | **15,3 à 15,9 cm** | 3 863 → 8 |
| Saut de 3,5 cm | pas écartée (sous le seuil) | pas écartée | 0 → 0 |
| Sauts de 5,3 et 8,8 cm | à la seconde | à la seconde (par la veille) | 0 → 0 |

Sur ces 72 passages avec la veille de hauteur, **aucune autre base n'est écartée à tort, et aucun
passage n'a une fausse fixation de plus**. Le retard à la détection (1,5 à 3 cm au-delà du seuil,
11 cm à 60 mm/min) est celui du lissage de deux minutes et des 30 s de tenue.

**Les 189 passages** (banc, trous et bords, sites réels ; mêmes réglages) :

| Campagne | Fausses fixations sans → avec | Époques fixées | Passages avec plus de fausses fixations | Bases immobiles écartées |
|---|---|---|---|---|
| Banc (99 passages) | 619 → 548 | 70,6 % → 70,5 % | 0 | **7** (5 fois la base à fort multitrajet, 2 fois par satellites bas) |
| Trous et bords (36) | 206 → 206 | identiques au bit près | 0 | 0 |
| Sites réels (54) | 372 → 372 | identiques au bit près | 0 | 0 |

Jusque-là la règle est tenue : un gain, et aucun passage avec une fausse fixation de plus.

**Mais quand la troposphère change vraiment, la veille de hauteur se trompe.** 27 passages de plus
(réseau de 60 km, trois graines, par temps calme, à gradient et agité), avec et sans elle :

| Scène | Bases immobiles écartées | Époques fixées sans → avec | Fausses fixations sans → avec |
|---|---|---|---|
| Relief de 800 m | 0 | 77,3 % → 77,3 % | 0 → 0 |
| Cellule humide de 5 cm | 0 | 68,4 % → 68,4 % | identiques |
| **Humidité quatre fois plus variable** | **4 à chacun des 9 passages** | **77,8 % → 51,8 %** | **0 → 356** |

Par humidité variable, l'écart troposphérique d'une liaison, tenu pour constant, change de quelques
centimètres en quelques minutes ; il se lit comme une hauteur, et il n'est **pas** commun à tout le
réseau à l'échelle de 60 km : quatre bases immobiles sur sept sont écartées, le rover perd un tiers
de ses époques fixées et gagne des fausses fixations. Avec l'écart troposphérique libre, ce défaut
disparaît, mais la dérive n'est plus vue (bruit de 6 à 10 cm).

**Verdict : mesurée, non retenue.** La veille de hauteur reste dans le code, **éteinte**
(`--hauteur 0.045 --hauteur-tropo-tenue` pour l'essayer). Ce qu'elle apporte (une dérive verticale
de 3 à 60 mm/min vue entre 6 et 16 cm, au lieu de 12 à 120 cm) ne vaut pas ce qu'elle coûte par
temps humide. Pistes pour la reprendre, non essayées : comparer une base à ses seules voisines
proches (le mode commun de la troposphère tient mieux à 30 km qu'à 60) ; un filtrage sidéral, qui
sépare le multitrajet de la hauteur ; un seuil qui suit l'agitation mesurée du réseau.

### 9.3 Les trous du flux : deux façons de les supprimer — mesurées, non retenues

Rappel (§ 8.5) : 134 trous de 2 s au plus sur les 99 passages du banc, pendant l'attente qui
précède un repli sur une base seule.

| Façon | Trous | Fausses fixations (99 passages) | Passages avec plus | Verdict |
|---|---|---|---|---|
| Réglage livré (attente de 3 s) | 134 (260 époques) | 619 | — | — |
| Repli immédiat sur la base seule (`--repli-immediat`) | **0** | 609 | 1 (`multitrajet`, 30 km : 23 → 27) | non retenu : un passage en a davantage, et le rover redémarre plus (`base-saute` 0 → 8, `derive` 39 → 47) |
| Pont de proximité pendant l'attente (`--pont 50`) | 80 (160 époques) | 637 | 4 (`agitee`, 60 km : 0 → 6, 0 → 2, 0 → 10) | non retenu : par atmosphère agitée, deux secondes de proximité à 17–34 km suffisent à faire fixer faux |

Les trous restent donc : deux secondes sans correction valent mieux qu'une correction douteuse.

### 9.4 Réglages livrés après ces pistes

| Réglage | État |
|---|---|
| Réparation des sauts de cycle des bases (`reparer_sauts`, tout ou rien par satellite, retrait après un demi-cycle) | **livré** |
| Veille de hauteur par le mode commun (`--hauteur`) | mesurée, non retenue (§ 9.2) ; reste dans le code, éteinte |
| Repli immédiat, pont de proximité | mesurés, non retenus |

## 10. Bilan final du VBS+ (22/11/2026)

Tout est **simulé**. Le dossier de données réelles (`donnees-reelles/`)
n'existe pas sur cette machine au 22/11/2026 : le rejeu sur données réelles **n'est pas fait**.

Les chiffres de ce bilan sont ceux du VBS+ **tel que livré** (aucune option), rejoué avec le code
final sur les 189 passages : 99 du banc, 36 de trous et de bords, 54 sur les sites réels.

### 10.1 En bref

Sur les 99 passages du banc (1 544 400 époques par méthode, les 11 scénarios, de 2,5 à 53 km) :

| Méthode | Époques fixées | Fausses fixations | Fausses pour 10 000 époques fixées |
|---|---:|---:|---:|
| Base seule | 57,9 % | 137 755 | 1 540 |
| VRS actuel | 73,2 % | 99 084 | 877 |
| VBS actuel | 73,1 % | 98 759 | 875 |
| **VBS+** | **71,1 %** | **520** | **4,7** |

Le VBS+ fixe à peu près autant que le VRS et le VBS (2 points de moins), avec **190 fois moins de
fausses fixations**. Les deux points perdus sont des époques qu'il refuse de servir en phase quand il
n'en est pas sûr.

### 10.2 Par tranche de distance à la base la plus proche (banc, 99 passages)

Époques fixées / fausses fixations.

| Tranche | Base seule | VRS | VBS | **VBS+** | VBS+ : précision à 95 % (plan / hauteur) |
|---|---:|---:|---:|---:|---:|
| 0–5 km | 68,3 % / 21 162 | 74,3 % / 19 651 | 74,2 % / 19 764 | **71,5 % / 18** | 22 / 46 mm |
| 5–10 km | 69,8 % / 24 264 | 79,1 % / 20 864 | 79,3 % / 20 955 | **76,0 % / 131** | 22 / 41 mm |
| 10–15 km | 64,0 % / 10 896 | 76,1 % / 7 134 | 76,6 % / 7 100 | **80,7 % / 19** | 23 / 43 mm |
| 15–20 km | 59,3 % / 21 249 | 75,2 % / 15 077 | 75,5 % / 14 999 | **78,2 % / 94** | 22 / 48 mm |
| 20–30 km | 53,8 % / 21 969 | 68,6 % / 14 400 | 68,5 % / 14 123 | **65,7 % / 86** | 21 / 49 mm |
| 30–40 km | 50,1 % / 20 384 | 74,8 % / 12 159 | 74,0 % / 12 037 | **73,5 % / 49** | 20 / 39 mm |
| 40–50 km | 47,7 % / 9 783 | 65,7 % / 5 541 | 65,8 % / 5 542 | **59,0 % / 80** | 23 / 45 mm |
| 50–75 km | 38,8 % / 8 048 | 65,2 % / 4 258 | 65,2 % / 4 239 | **55,4 % / 43** | 20 / 52 mm |

Première fixation : 15 à 25 s pour le VBS+, 16 à 23 s pour le VRS et le VBS. La précision à 95 % du
VRS et du VBS, fausses fixations comprises, va de 53 à 123 mm en plan.

### 10.3 Par scénario (banc, VBS+)

| Scénario | Époques fixées | Fausses fixations |
|---|---:|---:|
| calme | 85,9 % | 0 |
| gradient | 83,3 % | 4 |
| agitée | 49,5 % | 6 |
| satellites bas | 89,9 % | 14 |
| multitrajet | 59,8 % | **277** |
| signal faux | 52,1 % | **218** |
| saut de signal | 85,9 % | 0 |
| horloge de satellite | 85,9 % | 0 |
| base qui saute | 57,8 % | 0 |
| base qui dérive | 56,9 % | 0 |
| coupure | 75,6 % | 1 |

Ce qui reste : le multitrajet fort (277) et le signal qui devient faux (218). La cause des 218
n'est **pas établie**.

### 10.4 Trous, bords et sites réels

| Campagne | Base seule | VRS | VBS | **VBS+** |
|---|---:|---:|---:|---:|
| Trous et bords du réseau (36 passages, 421 200 époques) | 23,5 % / 544 | 23,5 % / 544 | 23,5 % / 544 | **24,2 % / 206** |
| Sites réels Centipède et M3G (54 passages, 194 400 époques) | 56,1 % / 26 904 | 57,9 % / 22 325 | 57,7 % / 24 553 | **60,4 % / 372** |

Dans un trou ou hors du réseau, à plus de 50 km de toute base, le VBS+ **ne sert que le code** : 0 %
d'époques fixées, 0 fausse fixation, là où la base seule en fixe 2 à 9 % avec 118 fausses. C'est le
régime que la station virtuelle d'état du PPP-RTK doit reprendre (`docs/ppp-rtk/resultats.md`).

### 10.5 Réglages livrés

| Réglage | Valeur | Où |
|---|---|---|
| Veille d'intégrité des bases (liaisons, règle robuste, différence temporelle, quarantaine par signal) | active | § 2 |
| Filtre et seuil en plan de la veille | bruit de mesure **6 mm**, seuil en plan **2,5 cm** (12 mm et 2,0 cm essayés du 29/11 au 04/12/2026, refusés) | § 11 |
| Garde de courbure | **8 cm** (décision du 22/11) | § 2.11 |
| Station témoin | à **5 km au plus**, moyenne sur **deux minutes** (décision du 22/11) ; elle joue quand une base libre sert de témoin | § 5.4 |
| Continuité de phase quand l'ancre change, niveau commun des ambiguïtés | active | § 4 |
| Repli sur le plan des bases restantes | jusqu'à **50 km** de la base restante (décision du 22/11) ; refusé si le pire satellite s'écarte du plan de plus de 8 cm | § 4.4, § 6.3 |
| Bord du réseau : plan en extrapolation | gain au plus 0,40, courbure au plus 3 cm, satellite médian à moins de 2 cm, 10 min après un refus | § 6.6 |
| Proximité | base à moins de 5 km | § 5.2 |
| Base seule en phase | jusqu'à **50 km** ; au-delà, **code seul** | § 6.4 |
| Terme d'altitude de la troposphère | **éteint** (décision du 22/11), activable (`--altitude`), à remesurer sur données réelles | § 7.5 |
| Sortie RTCM | 1005, 1006, 1033, 1008, MSM7 ; messages de station toutes les 10 s ; époque omise au-delà de 0,5 ms de la grille ; numéro de station changé à chaque nouveau départ | § 8 |
| Journal des métriques, fichier d'état du contrat 22 avec les champs `vbs_plus` | actifs | § 8.6, `telemetrie.md` |
| Réparation des sauts de cycle des bases | active (tout ou rien par satellite, retrait après un demi-cycle) | § 9.1 |

### 10.6 Retenu, mesuré non retenu, pas fait

**Retenu** (chaque fois : un gain, et aucun passage avec une fausse fixation de plus) : la veille
des bases ; la garde de courbure ; la continuité de phase et le niveau commun ; le plan des bases
restantes ; le bord sous contrôle ; la proximité ; le code seul au-delà de 50 km ; la station témoin ;
la sortie RTCM par les trames ; le changement de numéro de station à chaque nouveau départ ; la
réparation des sauts de cycle des bases (banc 619 → 520, `saut-signal` 99 → 0).

**Mesuré, non retenu** (chiffres dans la section citée) :

| Idée | Pourquoi | Section |
|---|---|---|
| Plan des bases sans limite de distance | fausses fixations au-delà de 50 km | § 6.5 |
| Krigeage à la place du triangle, krigeage dans le plan des bases | pas de gain sans fausse fixation de plus | § 7.4 |
| Surface ionosphérique régionale | pas de gain (hors banc) | § 7.3 |
| Nouveau départ signalé par les seuls temps de verrouillage | le rover n'oublie que ses entiers : 56,6 → 51,8 % en `derive` | § 8.3 |
| Repli immédiat sur la base seule (0 trou dans le flux) | un passage 23 → 27 | § 9.3 |
| Pont de proximité pendant l'attente | quatre passages moins bons | § 9.3 |
| Veille de hauteur par le mode commun | par temps humide : 4 bases immobiles écartées sur 7, 0 → 356 fausses fixations | § 9.2 |

**Prêt, éteint** : le terme d'altitude de la troposphère (`--altitude`).

**Pas fait** :

- le **rejeu sur données réelles** (pas de dossier de données sur cette machine), et l'outil qui
  transforme des RINEX en scène du banc ;
- le **service en continu** (écoute du caster, connexions des rovers) : la sortie est prouvée époque
  par époque au banc, pas sur un réseau ;
- le filtrage sidéral et la fermeture des triangles (reportés par décision du 22/11) ;
- le message 1230 (le banc n'a pas de GLONASS) ;
- la cause des 218 fausses fixations de `signal-faux`, et celle de deux passages de l'épreuve des
  demi-cycles non annoncés (0 → 1, § 9.1) ;
- aucun essai sur un vrai récepteur : le rover du banc est le moteur du projet, pas un UM980.

## 11. Depuis ce bilan : un réglage de la veille essayé puis refusé, BeiDou et GLONASS au banc (29/11 au 04/12/2026)

Mesures et détail : `docs/reel/resultats-3.md` (protocole `docs/reel/protocole-3.md`).

**Un réglage de la veille essayé, puis refusé.** Le propriétaire avait retenu le 29/11/2026 un bruit de mesure du
filtre de 12 mm (au lieu de 6) et un seuil en plan de 2,0 cm (au lieu de 2,5). Après les mesures ci-dessous, **il
l'a refusé le 04/12/2026 : le réglage livré reste 6 mm et 2,5 cm.** Sur les 189 passages simulés de ce bilan, ce
réglage ne changeait rien :

| Jeu simulé | Fausses fixations du VBS+, ancien → nouveau réglage | Passages qui empirent | Époques fixées |
|---|---:|---:|---:|
| Banc, 99 passages | 520 → 520 | 0 | 71,15 % → 71,15 % |
| Trous et bords, 36 passages | 206 → 206 | 0 | identiques |
| Sites réels simulés, 54 passages | 372 → 372 | 0 | identiques |

Les chiffres du § 10 sont ceux du VBS+ livré. Ce que ce réglage ferait sur le réel :

- **fausses alertes** : deux à trois fois moins par passage d'une heure en Alsace (1,73 → 0,56 le 14 novembre,
  1,44 → 0,75 le 20 janvier) ; 29 % de moins sur 24 heures d'affilée ; sur deux réseaux jamais vus (Nord et
  Île-de-France), 44 % de moins par passage d'une heure et 9 % de moins sur 24 heures ;
- **pannes** : le saut est vu à la seconde, la dérive en plan entre 2,5 et 3,6 cm (avant : 2,7 à 3,3 cm) ;
- **fausses fixations** : la règle « aucune de plus, passage par passage, pour les rovers à deux constellations
  ou plus » est tenue par le premier rover d'évaluation sur l'Alsace, **pas par le second** (deux passages, +15 s
  et +3 s) ; sur les réseaux jamais vus, un passage empire pour chaque rover. Les rovers GPS seul sont un cas
  toléré ; le second rover y compte un passage de 0 à 848 secondes.

**BeiDou et GLONASS au banc** (simulateur et rejeu des stations du RGP), avec des rovers à trois constellations.
BeiDou passe dans le cœur réseau ; GLONASS n'a pas de correction de réseau, le VBS+ le sert depuis sa base
d'ancrage. Hors du cas ci-dessous, les deux rovers s'accordent : BeiDou fait fixer un peu plus (+1,5 et +0,7
point), GLONASS ne change rien de mesurable, sans hausse établie des fausses fixations ; le VBS+ fixe alors autant
ou plus que le VRS jusqu'à 50 km.

**Limite découverte : une base à horloge non asservie** (IGNP, Septentrio PolarX5). Le VBS+ livré mélange mal ses
mesures avec celles des autres bases : avec IGNP comme base, le second rover fixe 47 % du temps contre 89 % avec le
VRS et compte 35 épisodes de fausse fixation contre 1 ; une panne posée sur cette base n'est pas vue. Base seule,
VRS et VBS n'en souffrent pas. Non corrigé. Les bases à bas coût (u-blox F9P) ont la même horloge libre.

### Références

Citées **de mémoire** : aucune connexion hors GitHub n'est permise à cet agent, elles n'ont donc
pas pu être vérifiées en ligne. À contrôler avant toute publication.

- P. J. G. Teunissen, « Quality control in integrated navigation systems », *IEEE Aerospace and
  Electronic Systems Magazine* 5(7), 1990, p. 35-41 (procédure DIA).
- P. J. G. Teunissen, « Batch and recursive model validation », chapitre 24 du *Springer Handbook
  of Global Navigation Satellite Systems*, 2017.
- D. Odijk, *Fast precise GPS positioning in the presence of ionospheric delays*, thèse, TU Delft,
  2002 (ionosphère pondérée).
- S. Verhagen, P. J. G. Teunissen, « The ratio test for future GNSS ambiguity resolution », *GPS
  Solutions* 17(4), 2013, p. 535-548.
- P. J. G. Teunissen, P. Joosten, C. Tiberius, « Geometry-free ambiguity success rates in case of
  partial fixing », *Proceedings of ION NTM 1999*.
- A. Parkins, « Increasing GNSS RTK availability with a new single-epoch batch partial ambiguity
  resolution algorithm », *GPS Solutions* 15(4), 2011, p. 391-402.
- K. Choi, A. Bilich, K. M. Larson, P. Axelrad, « Modified sidereal filtering : implications for
  high-rate GPS positioning », *Geophysical Research Letters* 31, L22608, 2004.
- G. Blewitt, « An automatic editing algorithm for GPS data », *Geophysical Research Letters*
  17(3), 1990, p. 199-202 (sans géométrie, Melbourne-Wübbena).
- F. van Graas, A. Soloviev, « Precise velocity estimation using a stand-alone GPS receiver »,
  *NAVIGATION* 51(4), 2004, p. 283-292 (vitesse par différence temporelle de phase) ; T. Takasu,
  manuel de RTKLIB (détection des sauts de cycle). Aucune méthode commerciale brevetée n'a été
  consultée.
- E. S. Page, « Continuous inspection schemes », *Biometrika* 41, 1954, p. 100-115 (test
  cumulatif).
- L. Wanninger, « The performance of virtual reference stations in active geodetic GPS-networks
  under solar maximum conditions », *Proceedings of ION GPS-99* ; G. Fotopoulos, M. E. Cannon,
  « An overview of multi-reference station methods for cm-level positioning », *GPS Solutions*
  4(3), 2001.
- R. Schmid et al., « Generation of a consistent absolute phase-center correction model for GPS
  receiver and satellite antennas », *Journal of Geodesy* 81, 2007, p. 781-798.
- H. Moritz, *Advanced Physical Geodesy*, Wichmann, 1980 ; J. F. Raquet, *Development of a method
  for kinematic GPS carrier-phase ambiguity resolution using multiple reference receivers*, thèse,
  Université de Calgary, 1998 (piste 4, étape 3).
