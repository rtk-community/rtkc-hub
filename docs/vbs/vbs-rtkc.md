# VBS RTK Community : une station virtuelle par tuile, sur le moteur réseau de C-4

Étude, prototype et banc du 19/11/2026 (branche `travail/vbs-rtkc`, PR #267 en brouillon, contient
#264). **Tout est simulé** : le serveur du RGP de l'IGN n'est pas joignable depuis la machine de
travail (refus du mandataire réseau, essayé une fois le 19/11 à 12 h 04 UTC) ; la marche à suivre
pour rejouer sur des données réelles est au § 6. Écrit en salle blanche : rien n'est repris de
vbsd (`docs/vbs/salle-blanche.md`).

## En bref

- **Ce que c'est** : un nouveau mode de `gnss-vrs`, à côté du VRS. Le territoire est découpé en
  tuiles hexagonales de taille réglable ; une station virtuelle est fabriquée au centre de chaque
  tuile occupée et partagée par tous les rovers de la tuile ; une tuile n'est servie que si le
  réseau y est sûr, sinon le rover est renvoyé à la base la plus proche, comme en VRS. Sortie au
  format Centipède (`ADVNULLANTENNA`, hauteur 0, 1005 = 1006, 1033 = 1008).
- **Ce que le banc a appris** (simulation, même banc que #264) : un rover à quelques kilomètres de
  la station virtuelle voit ce que l'atmosphère change sur ces kilomètres, que son récepteur ne
  prévoit pas. Au-delà de **2 à 3 km par temps calme, 1 à 2 km par temps agité**, les fixations
  fausses montent. Le VBS RTK Community mesure donc à chaque époque la pente de l'atmosphère et donne
  au rover trop éloigné **sa propre station virtuelle** (celle du VRS).
- **À moyenne distance (18-33 km)**, ainsi réglé, il bat vbsd sur tous les critères sauf le temps
  de première fixation : 89 % d'époques fixées (vbsd 80 et 85 %), 9 fixations fausses pour 10 000
  époques fixées (vbsd 435 et 153), 12,5 mm en plan (24 et 16,5), 18,6 mm en hauteur (30 et 28) ;
  première fixation en 26 s (18 et 19 s).
- **Mais il ne coûte pas moins cher que le VRS** avec des tuiles de 10 à 20 km : pour être aussi
  sûr, il donne leur propre station à 96 à 99 % des rovers. Sans le contrôle de pente, il coûte
  une synthèse par tuile au lieu d'une par rover (19 fois moins de calcul pour 1 000 rovers
  avec des tuiles de 10 km, 60 fois avec 20 km), mais fait 8 fois plus de fixations fausses que
  le VRS (2 à 6 fois moins que vbsd). Le VRS lui-même est peu coûteux : 0,29 ms par rover et par
  seconde sur le processeur de mesure, soit 29 % d'un cœur pour 1 000 rovers (estimé 60 à 90 %
  d'un cœur de Raspberry Pi 5).
- **Taille de tuile** : à niveau de sûreté égal, la taille ne change presque rien (10 km : 89,2 %,
  15 km : 89,4 %, 20 km : 89,5 %) puisque presque tous les rovers ont leur station ; sans contrôle,
  la plus petite est la meilleure (2 km : 88 % et 44 fausses pour 10 000 époques fixées ; 10 km :
  84 % et 71 ; 20 km : 75 % et 130).
  Le partage ne devient réel qu'avec des tuiles de 2 à 3 km, utiles là où les rovers sont serrés.

## 1. Ce qu'est le VBS RTK Community

Le mode VRS de `gnss-vrs` (chaîne de C-4) fabrique une station virtuelle **par rover**, à sa
position. Un VBS (« virtual base station » partagée) en fabrique une **par zone**, et tous les
rovers de la zone reçoivent le même flux : le coût dépend du nombre de zones occupées, plus du
nombre de rovers. Le VBS RTK Community est ce mode, ajouté à côté du mode VRS (`gnss-vrs`, module
`tuiles`), sur le même cœur réseau et la même fabrication.

### 1.1 Les tuiles

- **Hexagones réguliers**, « pointe en haut », posés sur le plan tangent à une origine fixe (le
  centre du réseau ou un point choisi une fois pour toutes). Ajouter ou retirer une base ne
  déplace aucune tuile. Coordonnées axiales et arrondi cubique, la méthode classique des grilles
  hexagonales [Patel 2013] ; l'hexagone est la forme qui couvre le plan avec la plus petite
  distance maximale au centre pour une surface donnée, et dont les six voisines sont à la même
  distance, d'où son usage dans les grilles globales [Sahr et al. 2003] et H3 [Uber 2018].
- **Taille** = rayon centre-sommet `R`, c'est-à-dire **la plus grande distance entre un rover et
  la station virtuelle de sa tuile**. Deux centres voisins sont à `R·√3`, une tuile couvre
  `2,6·R²` (260 km² pour 10 km). Essayé : 10, 15 et 20 km, puis 2 et 3 km (§ 3). Avec la marge
  (§ 1.5), un rover peut s'éloigner un peu plus avant de changer de tuile.
- **Identifiant RTCM** d'une tuile : 1 à 4 095, différent pour toutes les tuiles d'un bloc de
  63 × 65 tuiles (1 000 km de côté avec `R` = 10 km) ; deux tuiles proches n'ont jamais le même,
  un rover qui change de tuile voit toujours la station changer.

### 1.2 Le point fabriqué

Le flux d'une tuile est fabriqué **au centre de la tuile**, à la hauteur du sol en ce point :

- le centre est le point qui rend la plus petite la distance du pire rover (`R`) ; un point « plus
  utile » qui suivrait les rovers (barycentre des abonnés) changerait à chaque arrivée et ferait
  repartir **tous** les rovers de la tuile (nouvelle position de base, entiers à refixer) ;
- la hauteur compte : une station virtuelle à la hauteur interpolée des bases (jusqu'à 100 à 200 m
  au-dessus des rovers du banc) donne 3,5 fois plus de fixations fausses au même point (voie Fb0 :
  114 contre 33 sur 43 200 époques, § 3.2) et 6 mm de plus sur la hauteur médiane. En service, la
  hauteur du sol au centre de chaque tuile se lit une fois dans un modèle numérique de terrain
  public (par exemple le RGE ALTI de l'IGN, Licence Ouverte) et se range dans la table des tuiles ;
  le terrain du banc est plat, à 60 m (`--hauteur 60`).

### 1.3 Admission : une tuile n'est servie que si l'état du réseau y est sûr

À chaque époque, pour chaque tuile qui a au moins un abonné (`gnss-vrs` `tuiles::service`) :

| Contrôle | Où | Refus (en-tête `X-VBS-Rule`) |
|---|---|---|
| le centre est dans un triangle du maillage | centre | `HORS` |
| ce triangle **ferme** à cette époque (aucune fermeture en échec) | centre | `OUVERT` |
| ses **trois liaisons sont fixées** : au moins 7 satellites corrigés, au moins 4 fermés sur chaque côté | centre | `PEU` |
| aucune base du triangle **mise de côté** par la surveillance des bases | centre et rover | `BASE` |
| zone **non retirée par la station témoin** | centre et rover | `TEMOIN` |
| le rover lui-même est dans le maillage, dans un triangle qui ferme | rover | `HORS`, `OUVERT` |

Les quatre premiers contrôles sont ceux du mode VRS (`synthese::juger`), appliqués au centre ; la
zone servie reste celle du mode VRS (une tuile ne l'étend pas au-delà du maillage). Un rover
refusé est **renvoyé vers la base la plus proche**, avec la règle du refus, comme en mode VRS : le
caster sert alors cette base.

### 1.4 Le contrôle de pente (mesuré nécessaire, § 3.3)

Un rover à la distance `d` du centre voit, en plus de l'erreur de la station virtuelle, ce que
l'atmosphère change entre le centre et lui : environ `pente × d`. Les récepteurs, eux, supposent
qu'une base à `d` km a une ionosphère différente de `2 ppm × d` au plus (c'est l'ordre de grandeur
des réglages courants, et celui du rover du banc : 1 cm à 3 km, 1,8 cm à 9 km). Une station
virtuelle à quelques kilomètres les trompe : ils croient la ligne courte, serrent l'ionosphère, et
fixent des entiers faux. C'est le défaut connu de l'interpolation linéaire du VRS face à une
ionosphère qui n'est pas plane [Wanninger 2004], ici aggravé par la distance.

Le service mesure donc, à chaque époque, la **pente du champ d'erreurs** satellite par satellite
dans le triangle du centre et dans celui du rover (ionosphère et part non dispersive, débarrassées
du terme commun à chaque constellation, comme une double différence), et prévoit l'écart du **pire
satellite** pour ce rover : `écart = pente_max × d`. C'est l'indice de perturbation du réseau de
Wanninger, calculé par satellite et rapporté à la distance du rover.

- Écart prévu ≤ **2 cm** (`ECART_MAX_M`, réglable) : le rover reçoit le **flux partagé** de sa
  tuile.
- Au-delà : il reçoit **sa propre station virtuelle**, fabriquée à sa position par le mode VRS
  (identifiant 0, même convention de sortie), replacée s'il s'en éloigne de plus de 5 km.
- Retour au flux de la tuile après **10 minutes** d'écart prévu sous 1 cm (hystérésis : chaque
  changement de référence fait repartir le rover).

Le seuil de 2 cm vient du banc (§ 3.3) : au-delà, les fixations fausses montent nettement ; en
deçà, elles restent celles du mode VRS. D'autres statistiques (deuxième pire satellite, médiane)
laissent passer bien plus de fixations fausses : c'est le pire satellite qui fait l'entier faux.
Deux idées essayées et écartées (§ 3.3) : un masque d'élévation de la sortie (15° ou 20°), et le
retrait des seuls satellites trop pentus du flux partagé ; toutes deux **augmentent** les
fixations fausses (moins de satellites, contrôle d'intégrité plus faible chez le rover).

### 1.5 Changement de tuile avec une marge

Un rover garde sa tuile tant qu'il n'en est pas sorti de plus de la **marge** (1 km par défaut :
distance hexagonale au centre ≤ apothème + marge), puis passe dans la tuile qui le contient
vraiment ; il ne revient en arrière qu'une fois 1 km au-delà de l'autre bord. C'est l'hystérésis
des changements de cellule en téléphonie mobile [Pollini 1996]. Essai : un rover qui zigzague à
±300 m autour d'un bord (200 positions) change plus de 150 fois de tuile sans marge, jamais avec
500 m. La base la plus proche (voie A du rover qui roule) suit la même règle : elle ne change que
si une autre base est plus proche de plus de 1 km.

### 1.6 Convention de sortie

Consigne Centipède (`docs/antenne/1033-et-calibration.md` § 1.3, branche `travail/antenne-1033`) :
une station virtuelle est un point sans antenne, dont les mesures valent pour toutes les fréquences
au point annoncé. Le flux d'une tuile envoie donc :

- **1005 et 1006** avec exactement la même position (le centre de la tuile), hauteur 1006 = **0**,
  drapeau « station calculée » (DF141) ;
- **1033 et 1008** avec le même nom, sur 20 caractères : `ADVNULLANTENNA  NONE`, montage 0,
  numéro de série vide ; récepteur annoncé `RTKC VBS TUILES` (aucune marque) ;
- puis les **MSM7** GPS et Galileo.

Les messages de station partent toutes les 10 s, et tout de suite à un rover qui arrive dans la
tuile (ou qui revient de sa station personnelle). La station personnelle suit la même convention,
à la position du rover, identifiant 0.

### 1.7 Familles de récepteurs : pas de cloisonnement

Le cœur réseau traite tout le réseau, toutes familles confondues : une paire de fréquences par
constellation pour tout le réseau, un code GPS L2 par base choisi d'après ce qu'elle suit vraiment
(L2 P(Y) ou L2C), un triangle aux côtés incomparables compté à part, jamais additionné (règles déjà
en place dans `gnss-engine::netrtk`). Le banc mesure l'effet d'un parc mêlé (familles F9P, UM980,
mosaic simulées, § 3.6).

### 1.8 Intégration prévue dans le caster (non faite)

Le service parle déjà le contrat du caster pour le VRS (`gnss-vrs` `service.rs`) : le caster ouvre
`GET /<lat>/<lon>/<alt>?c=<id>`, puis relaie les GGA du rover sur la même connexion ; une réponse
404 avec `X-VBS-Rule` et `X-VBS-Reason` le fait servir la base la plus proche. Pour le VBS :

1. **Point de montage `VBS`** dans la table du caster, à côté de celui de la station virtuelle :
   le rover s'y connecte et envoie sa GGA (comme pour le VRS).
2. Le caster transmet la GGA au service (même requête que le VRS). Le service répond 200 avec le
   flux de la tuile (ou la station personnelle), en-têtes `X-VBS-Rule: VBS` et
   `X-VBS-Station: <identifiant>` ; ou 404 avec la règle du refus.
3. **Une connexion par rover** reste nécessaire entre le service et le caster pour la GGA ; le
   partage porte sur la fabrication (une synthèse et un encodage par tuile, le même tampon remis à
   tous les abonnés). Une variante plus économe en connexions : une connexion par tuile, et le
   caster qui recopie le flux vers chaque rover de la tuile (il le fait déjà pour une base
   ordinaire). Elle demande au caster de connaître la tuile d'un rover : à décider avec l'auteur du
   caster.
4. **Repli** : sur 404, le caster sert la base la plus proche (règles `HORS`, `OUVERT`, `PEU`,
   `BASE`, `TEMOIN`), et réessaie le service à la cadence qu'il applique déjà au VRS. La règle des
   3 s du mode VRS (flux fermé après 3 s sans époque valide) s'applique telle quelle.
5. Rien n'est modifié dans le caster ni dans le hub par ce chantier, et **le mode tuiles n'a pas
   encore d'écoute réseau** : il existe comme bibliothèque (`ServiceTuiles`) et commandes de banc.
   L'étape suivante est de le brancher dans `gnss-vrs repetition reseau` (le service en continu du
   mode VRS, qui a déjà l'écoute, la lecture des GGA, la surveillance des bases et le témoin),
   derrière une option, puis de le répéter en temps réel comme le VRS.

### 1.9 Ce qui ne change pas

Le mode VRS est inchangé : les fichiers du mode VRS ne sont touchés que pour rendre visibles dans
le crate deux fonctions existantes (`station_du_coeur`, `Options::lire`) et ajouter la commande
`gnss-vrs tuiles` au binaire. Tous les essais de `gnss-engine` et `gnss-vrs` passent à l'identique
(§ 2), et la voie E du banc donne les mêmes chiffres que #264, au chiffre près (§ 3.1).

## 2. Le code

| Fichier | Contenu |
|---|---|
| `crates/gnss-vrs/src/tuiles/pavage.rs` | `Pavage` (plan tangent, tuile d'un point, centre, sommets, distance hexagonale), `Tuile` (voisines, pas, identifiant RTCM), `Affectation` (changement avec marge) |
| `crates/gnss-vrs/src/tuiles/service.rs` | `ServiceTuiles` : abonnés, un `Flux` par tuile, admission (`Refus`, `Gardes` : surveillance des bases et témoin), contrôle de pente (`Pentes`, `pentes`), station personnelle, repli ; `trames_station` (1005, 1006, 1033, 1008) |
| `crates/gnss-vrs/src/tuiles/banc.rs` | `gnss-vrs tuiles fabrique` (rover fixe à `d` km du centre), `parcours` (rover qui roule, avec `--vrs-suivi-km` pour la voie E), `charge` (coût pour N rovers) |
| `crates/gnss-vrs/src/tuiles/essais.rs` | essais du service sur le triangle simulé du crate |
| `bench/vbs-alternative/banc.py` | voies `F0`…`F18` (contrôle de pente), `Fs…` (sans), `Fb…` (hauteur des bases) ; variante `parc` |
| `bench/vbs-alternative/realisme.py` | familles `um980` et `mosaic` |
| `bench/vbs-alternative/tuiles.py` | `tailles` (agrégation par taille de tuile), `roule` (rover qui roule), `charge` (coût) |

**Essais** (`cargo test -p gnss-vrs --lib tuiles`, 13) :

- découpage et voisinage : `chaque_centre_est_dans_sa_tuile_et_les_voisines_se_touchent`,
  `un_point_appartient_a_la_tuile_du_centre_le_plus_proche` (5 000 points tirés),
  `les_sommets_sont_au_rayon_et_un_sommet_est_au_nord`,
  `le_centre_ecef_retombe_sur_le_centre_du_plan`, `identifiants_differents_dans_le_voisinage` ;
- changement de tuile avec marge : `la_marge_evite_les_bascules_en_bordure`,
  `changement_de_tuile_avec_marge_pour_un_rover_qui_roule` ;
- admission : `hors_du_reseau_le_rover_est_renvoye_vers_la_base_la_plus_proche`,
  `un_triangle_ouvert_une_base_de_cote_ou_un_temoin_retirent_la_tuile` ;
- partage d'un flux : `un_flux_par_tuile_partage_par_tous_ses_rovers` (cinq rovers, deux
  synthèses, le même tampon pour les rovers d'une tuile) ;
- sortie RTCM : `la_sortie_suit_la_convention_centipede` (1005 = 1006, hauteur 0, 1033 = 1008 =
  `ADVNULLANTENNA  NONE`, identifiant de la tuile dans les MSM7),
  `la_tuile_est_la_station_virtuelle_du_mode_vrs_a_son_centre` ;
- contrôle de pente : `un_rover_trop_loin_pour_la_pente_recoit_sa_propre_station`.

**Non-régression** (mesuré, 19/11/2026) : `cargo test -p gnss-vrs -p gnss-engine` avant et après
le chantier donnent les mêmes 339 essais réussis, aux mêmes noms (et les mêmes 6 ignorés) ; s'y
ajoutent les 13 essais du mode tuiles. `gnss-vrs repetition fabrique` (le mode VRS du banc) écrit
une station virtuelle identique, octet pour octet hors date du fichier, avec le binaire d'avant et
celui d'après. `cargo fmt`, `cargo clippy -p gnss-vrs -p gnss-engine --all-targets -- -D warnings` :
propres. Essais des scripts du banc : 19 (`python3 -m unittest discover -s bench/vbs-alternative
-p "test_*.py"`), dont 3 nouveaux.

## 3. Comparaison chiffrée

### 3.1 Protocole

Le banc de #264 (`bench/vbs-alternative`), sans changement de ses réseaux : mêmes cas (cible à
5, 10, 18, 23, 28, 33, 42, 50, 57 km de la base la plus proche, quatre autres bases autour),
mêmes graines, mêmes trois passages (calme ; agitée ; agitée, autre tirage), mêmes couches de
réalisme (deux fréquences, multitrajet), même rover d'évaluation (`gnss-ppp ppk`, moteur de ligne
de base du dépôt, cinématique), même fenêtre (une heure notée après 15 minutes de réseau en route,
six départs à froid de 10 minutes). Seconde contre-épreuve de #264 (MRTKLIB) : non relancée.

| Voie | Ce que reçoit le rover |
|---|---|
| A | la base la plus proche, seule |
| B | vbsd amont (commit `0810713`), recette servie, **à la position exacte du rover** (boîte noire) |
| C | vbsd + patchs d’un agent (recette servie de #264), à la position exacte (boîte noire) |
| E | le VRS de C-4 (`gnss-vrs`), à la position exacte |
| F*d* | VBS RTK Community : le rover est à *d* km du centre de sa tuile (*d* = 0, 1, 2, 3, 6, 9, 12, 15, 18), contrôle de pente (station personnelle au-delà de 2 cm d'écart prévu) |
| Fs*d* | le même **sans** contrôle de pente : le flux de la tuile à toute distance |
| Fb*d* | Fs*d* avec la hauteur interpolée des bases au lieu de celle du sol |

B et C sont notées **à la position exacte du rover**, comme dans #264 : c'est leur meilleur cas.
En service, vbsd sert lui aussi un point par zone, et ses rovers sont à quelque distance de ce
point ; F est notée à la distance réelle d'un rover au centre de sa tuile.

**Reproduction de #264** (mesuré) : A, B, C et E redonnent exactement les chiffres de #264 à
moyenne distance (55,2 % et 0 ; 80,1 % et 1 507 ; 85,1 % et 562 ; 89,6 % et 32), avec des
vbsd reconstruits ici en boîte noire et le moteur de cette branche.

**Par taille de tuile** (déduit) : un rover posé au hasard dans une tuile de rayon `R` est à une
distance du centre qui suit la surface de l'hexagone ; chaque voie F*d* reçoit le poids de la
tranche de distance qu'elle représente (`tuiles.py tailles`). C'est une moyenne pondérée des
mesures F*d*, pas une mesure de plus.

| Rayon de tuile | 0 km | 1 km | 2 km | 3 km | 6 km | 9 km | 12 km | 15 km | 18 km | Distance moyenne au centre |
|---|---|---|---|---|---|---|---|---|---|---|
| 2 km | 0,08 | 0,60 | 0,32 | | | | | | | 1,2 km |
| 3 km | 0,03 | 0,27 | 0,54 | 0,16 | | | | | | 1,8 km |
| 10 km | 0,003 | 0,02 | 0,05 | 0,17 | 0,44 | 0,32 | | | | 6,1 km |
| 15 km | 0,001 | 0,01 | 0,02 | 0,08 | 0,19 | 0,29 | 0,36 | 0,05 | | 9,1 km |
| 20 km | 0,001 | 0,006 | 0,01 | 0,04 | 0,11 | 0,16 | 0,22 | 0,27 | 0,18 | 12,2 km |

### 3.2 Moyenne distance (18 à 33 km), 12 passages

Quatre cas (18, 23, 28, 33 km de la base la plus proche) × trois passages ; 43 200 époques par
voie. A, B, C, E et F*d* mesurés ; les lignes « F, tuiles de *R* km » sont déduites (§ 3.1).
« Fausses / 10 000 » : fixations fausses pour 10 000 époques fixées, pour comparer des voies qui ne
fixent pas autant.

| Voie | Fixées | Fausses (nettes) | Fausses / 10 000 | Plan méd. / 95 % (mm) | Hauteur méd. / 95 % (mm) | 1re fixation méd. | Départs à froid sans fixation | Temps en station personnelle |
|---|---|---|---|---|---|---|---|---|
| A base la plus proche | 55,2 % | 0 (0) | 0 | 14,2 / 26,4 | 18,2 / 47,0 | 9 s | 36 sur 72 | |
| B vbsd amont | 80,1 % | 1 507 (0) | 435 | 24,1 / 40,7 | 29,9 / 79,6 | 18 s | 10 sur 72 | |
| C vbsd + patchs d’un agent | 85,1 % | 562 (0) | 153 | 16,5 / 33,3 | 27,7 / 74,9 | 19 s | 3 sur 72 | |
| E VRS de C-4, position exacte | 89,6 % | 32 (2) | 8,3 | 12,5 / 26,1 | 18,4 / 54,5 | 26 s | 1 sur 72 | |
| **F, tuiles de 10 km** | **89,2 %** | | **9,2** | **12,5** / 26 | **18,6 / 55,0** | 26 s | 1 sur 72 | 96 % |
| F, tuiles de 15 km | 89,4 % | | 8,7 | 12,5 / 26 | 18,5 / 54,7 | 26 s | 1 sur 72 | 98 % |
| F, tuiles de 20 km | 89,5 % | | 8,5 | 12,5 / 26 | 18,4 / 54,6 | 26 s | 1 sur 72 | 99 % |
| F, tuiles de 3 km | 86,9 % | | 18,9 | 12,5 | 20,4 / 59,9 | 24 à 26 s | 0 à 1 sur 72 | 68 % |
| F, tuiles de 2 km | 86,1 % | | 31,6 | 12,5 | 20,4 / 66,2 | 24 s | 0 à 1 sur 72 | 42 % |
| Fs, tuiles de 10 km, sans contrôle | 84,1 % | | 71 | 11,8 | 23,8 / 71,6 | 21 s | 1 à 5 sur 72 | 0 % |
| Fs, tuiles de 15 km, sans contrôle | 80,6 % | | 78 | 11,7 | 24,4 / 68,3 | 20 s | 5 à 12 sur 72 | 0 % |
| Fs, tuiles de 20 km, sans contrôle | 75,1 % | | 130 | 11,8 | 24,2 / 69,7 | 15 à 126 s | 5 à 23 sur 72 | 0 % |

Les voies mesurées, rover à *d* km du centre :

| *d* | F : fixées | F : fausses (nettes) | F : temps en station personnelle | Fs : fixées | Fs : fausses (nettes) |
|---|---|---|---|---|---|
| 0 km | 89,6 % | 33 (2) | 0 % | 89,6 % | 33 (2) |
| 1 km | 85,2 % | 172 (150) | 26 % | 87,7 % | 173 (151) |
| 2 km | 87,0 % | 33 (2) | 85 % | 87,2 % | 186 (138) |
| 3 km | 88,7 % | 32 (2) | 96 % | 85,9 % | 397 (369) |
| 6 à 18 km | 89,6 % | 32 (2) | 100 % | 84,4 à 64,0 % | 181 à 575 |

(Fs à 15 et 18 km : 11 passages notés ; dans le douzième, le centre de la tuile tombe hors du
maillage, la tuile est refusée et le rover est renvoyé à la base la plus proche.)

Lecture :

- **F bat B et C sur tout, sauf le temps de première fixation** : 89 % d'époques fixées contre 80
  et 85 %, 9 fixations fausses pour 10 000 époques fixées contre 435 et 153, 12,5 mm en plan
  contre 24 et 16,5, 18,6 mm en hauteur contre 30 et 28, moins de départs à froid sans fixation.
  La première fixation prend 26 s en médiane, contre 18 et 19 s : c'est celle du VRS (E), que F
  reprend presque toujours. Et B et C sont notées à la position exacte du rover, leur meilleur cas.
- **Mais avec des tuiles de 10 à 20 km, F n'est sûr qu'en donnant sa propre station à presque
  tous les rovers** (96 à 99 % du temps) : F fait alors ce que fait E, au coût de E (§ 3.7).
  L'objectif « nettement moins cher que E » n'est **pas** atteint à ces tailles avec le niveau de
  sûreté de E.
- **Sans contrôle de pente** (Fs, un flux par tuile pour tous), le coût est celui d'une synthèse
  par tuile, mais les fixations fausses montent avec la distance : 71 pour 10 000 époques fixées
  avec des tuiles de 10 km (8 fois E, mais 2 fois moins que C et 6 fois moins que B, à leur
  meilleur cas), et la fixation tombe à 84 % (sous C, 85,1 %).
- **Petites tuiles** (2 à 3 km) : entre les deux, le flux de la tuile sert 32 à 58 % du temps,
  avec 2 à 4 fois plus de fixations fausses que E. Le partage n'y fait baisser le coût que si les
  rovers sont nombreux à quelques kilomètres les uns des autres (§ 3.7).
- À 1 km du centre, F et Fs ont 172 et 173 fixations fausses, presque toutes dans un seul cas
  (m33, passage 3 : 158, en une longue fausse fixation de plusieurs minutes) ; le VRS au même
  endroit en a 23. Les fixations fausses arrivent par épisodes : un épisode de plus ou de moins
  change beaucoup les comptes, d'où des comptes qui ne croissent pas toujours avec la distance.
- **Hauteur de la station virtuelle** : avec la hauteur interpolée des bases au lieu de celle du
  sol, au centre même, 114 fausses au lieu de 33 et 24,3 mm de hauteur médiane au lieu de 18,4
  (voie Fb0, mesurée) : la hauteur du sol au centre de chaque tuile est nécessaire.

### 3.3 Pourquoi la distance au centre de la tuile coûte

Ce que montrent les voies Fs (le flux de la tuile à toute distance, sans contrôle) : les
fixations fausses apparaissent dès 3 km du centre, et pas seulement par atmosphère agitée
(mesuré, moyenne distance, 12 passages) :

| Rover à … du centre | 0 km | 3 km | 6 km | 9 km | 12 km | 15 km | 18 km |
|---|---|---|---|---|---|---|---|
| Fixées (Fs) | 89,6 % | 85,9 % | 84,4 % | 81,8 % | 77,3 % | 70,3 % | 64,0 % |
| Fausses (nettes) | 33 (2) | 397 (369) | 277 (238) | 181 (84) | 273 (149) | 575 (178) | 487 (143) |

À 3 km, l'essentiel vient de deux passages agités (251 et 131 fausses) ; à 6 km par temps calme,
17 fausses sur un cas. La cause est mesurée par le service lui-même : la pente du champ d'erreurs
pour le **pire satellite** (ionosphère et troposphère, sur le triangle, en double différence) vaut
en médiane **6 mm/km par atmosphère calme** (95 % des époques sous 17 mm/km) et **10 mm/km par
atmosphère agitée** (19 mm/km) ; pour le satellite médian, 1 à 3 mm/km. Le rover du banc, comme
la plupart des récepteurs, n'accorde que 2 mm/km (et au moins 1 cm) à une ligne de base : à 3 km
d'une station virtuelle, le pire satellite est déjà hors de ce qu'il tolère.

**Choix du seuil** (mesuré) : toutes les époques notées des voies Fs, classées selon l'écart
prévu pour le pire satellite, à la seconde près ; « gardées » = époques où le flux de la tuile
serait servi (les autres passent à la station personnelle) ; les époques à 0 km (43 200, 33
fausses, celles du VRS) sont toujours gardées.

| Seuil d'écart prévu | Époques gardées | dont hors du centre | Fixées | Fausses |
|---|---|---|---|---|
| 1 cm | 45 738 | 2 538 | 89,4 % | 35 |
| 1,5 cm | 50 163 | 6 963 | 89,4 % | 38 |
| **2 cm** | **57 824** | **14 624** | **88,5 %** | **41** |
| 3 cm | 76 567 | 33 367 | 85,9 % | 109 |
| 4 cm | 96 593 | 53 393 | 85,2 % | 406 |
| 6 cm | 131 030 | 87 830 | 84,0 % | 617 |
| aucun | 295 200 | 252 000 | 79,3 % | 2 223 |

Avec le pire satellite, 2 cm ne laisse passer que 8 fausses de plus que le VRS ; jugées sur le
deuxième pire satellite au même seuil, les époques gardées en portent 504, sur la médiane des
satellites 1 075.

**Essayé et écarté** (mesuré sur le cas le plus dur, m28 passage 3, rover à 9 km, 49 fausses sans
rien) : masque d'élévation de la sortie à 15° (142 fausses) ou 20° (88) ; retrait des seuls
satellites trop pentus du flux partagé (129 fausses à 9 km par temps calme au lieu de 34, 516 à
15 km au lieu de 29) ; comparaison de l'interpolation du triangle à un plan ajusté sur toutes les
bases (écart trop grand partout : le flux n'était presque plus servi). Retirer des satellites
affaiblit le contrôle d'intégrité du rover plus qu'il ne retire d'erreur.

**Conséquence** : avec des récepteurs qui supposent une ionosphère de ligne courte, un flux
partagé n'est sûr qu'à **2 à 3 km** de son point par atmosphère calme, **1 à 2 km** par
atmosphère agitée. Des tuiles de 10, 15 ou 20 km ne peuvent être sûres qu'en donnant leur propre
station à presque tous les rovers (96 à 99 % du temps, § 3.2).

### 3.4 Courte (5 et 10 km) et longue (42 à 57 km) distance

Mesuré, mêmes réglages (F : contrôle de pente ; Fs : sans). Fixées, fausses (nettes), plan et
hauteur médiane / 95 % en mm, première fixation médiane.

| Classe | Voie | Passages | Fixées | Fausses | Plan | Hauteur | 1re fixation |
|---|---|---|---|---|---|---|---|
| courte (5 et 10 km) | A | 6 | 86,4 % | 0 (0) | 11,2 / 21,5 | 15,2 / 42,9 | 12 s |
| courte | B | 6 | 83,5 % | 241 (62) | 15,0 / 31,1 | 30,2 / 73,7 | 12 s |
| courte | C | 6 | 79,4 % | 111 (16) | 14,0 / 29,5 | 27,1 / 70,3 | 12 s |
| courte | E | 6 | 94,1 % | 0 (0) | 9,5 / 21,3 | 17,7 / 43,7 | 16 s |
| courte | **F** (rover à 3 à 18 km du centre) | 6 | **94,1 %** | **0 (0)** | 9,5 / 21,3 | 17,7 / 43,7 | 16 s |
| courte | Fs, rover à 3 km | 6 | 92,3 % | 1 (1) | 9,7 / 22,5 | 21,0 / 49,6 | 13 s |
| courte | Fs, rover à 6 km | 6 | 88,5 % | 13 (0) | 10,0 / 24,5 | 22,7 / 55,3 | 12 s |
| courte | Fs, rover à 9 km | 6 | 81,0 % | 263 (75) | 10,6 / 28,4 | 24,7 / 67,1 | 15 s |
| longue, 42 km | A | 3 | 52,8 % | 0 (0) | 14,8 / 27,9 | 17,7 / 49,2 | 9 s |
| longue, 42 km | B | 3 | 57,2 % | 1 337 (19) | 38,7 / 56,3 | 36,6 / 110,2 | 18 s |
| longue, 42 km | C | 3 | 72,5 % | 932 (0) | 22,3 / 41,4 | 35,5 / 88,7 | 349 s |
| longue, 42 km | E | 3 | 72,2 % | 308 (1) | 18,6 / 32,4 | 21,3 / 78,4 | 331 s |
| longue, 42 km | **F** (3 à 18 km) | 3 | **72,2 %** | **308 (1)** | 18,6 / 32,4 | 21,3 / 78,4 | 331 s |
| longue, 42 km | Fs, rover à 6 km | 3 | 71,9 % | 196 (1) | 17,0 / 31,2 | 25,9 / 81,6 | 342 s |
| longue, 50 et 57 km | A | 6 | 32,9 % | 8 (6) | 14,6 / 26,9 | 17,5 / 46,9 | 28 s |
| longue, 50 et 57 km | B | 6 | 49,6 % | 4 982 (84) | 48,4 / 75,6 | 40,6 / 100,2 | 269 s |
| longue, 50 et 57 km | C | 6 | 62,7 % | 2 683 (68) | 27,1 / 43,5 | 44,3 / 104,3 | 18 s |
| longue, 50 et 57 km | E, F | 6 | non servi (`HORS`) : repli sur A | | | | |

- **Courte distance** : F (= E, la station personnelle prenant le relais) est la meilleure voie,
  sans fixation fausse. Sans contrôle, le flux partagé reste sûr jusqu'à 3 km environ (1 fausse),
  plus au-delà de 6 km.
- **42 km** : le réseau est trop lâche pour garantir l'entier ; E et F ont 308 fausses, moins que
  B et C (1 337 et 932), plus que A (0, mais 53 % fixé). C'est la limite du VRS lui-même, que F
  hérite ; le témoin est fait pour ce cas.
- **50 et 57 km** : la cible est hors du maillage ; E et F refusent (`HORS`), le caster sert la
  base la plus proche. vbsd sert, avec des milliers de fixations fausses.

### 3.5 Rover qui roule

Réseau de 12 bases en grille de 28 km (moyenne distance), rover qui part de l'ouest et roule
vers l'est à 15 m/s (54 km pendant l'heure notée, à 9 km au nord d'une ligne de bases), mêmes
trois atmosphères et mêmes graines que le banc fixe, GGA chaque seconde, marge de 1 km (mesuré,
`tuiles.py roule`). La « refixation » est le temps entre le changement de référence et la
première époque fixée ; le rover repart de zéro à chaque changement (nouveau 1005).

| Voie | Fixées | Fausses (nettes) | Plan méd. / 95 % (mm) | Hauteur méd. / 95 % (mm) | Changements par heure | Refixation méd. ; max |
|---|---|---|---|---|---|---|
| A, base la plus proche (marge 1 km) | 67,4 % | 163 (1) | 11,9 / 27,0 | 20,2 / 69,6 | 2 | 10 s ; 18 s |
| E, VRS replacé tous les 5 km | 54,1 % | 126 (0) | 11,3 / 25,1 | 24,7 / 74,2 | 11 | 17 s ; 216 s |
| F, tuiles de 10, 15 ou 20 km, contrôle de pente | 54,1 % | 126 (0) | 11,3 / 25,1 | 24,7 / 74,2 | 11 | 17 s ; 216 s |
| Fs, tuiles de 10 km sans contrôle | 53,7 % | 3 (3) | 14,3 / 29,4 | 27,5 / 63,6 | 6 | 14 s ; 615 s |
| Fs, tuiles de 15 km sans contrôle | 59,2 % | 174 (13) | 13,1 / 25,6 | 23,1 / 70,2 | 4 | 14 s ; 301 s |
| Fs, tuiles de 20 km sans contrôle | 65,4 % | 13 (10) | 12,8 / 28,8 | 17,6 / 52,7 | 2 | 253 s ; 550 s |

- Avec le contrôle de pente, le rover est en station personnelle presque tout le temps : F fait
  exactement comme E (même suite de références).
- Toutes les fausses fixations de A, E et F viennent du passage agité « 2 » ; le rover qui roule
  à 15 m/s est plus fragile que le rover fixe sous cette atmosphère, quelle que soit la base.
- Ici, la base la plus proche est **meilleure** que toutes les stations virtuelles : le parcours
  ne s'éloigne jamais de plus de 20 km d'une base (grille de 28 km), et chaque changement de
  référence coûte une refixation. Ce scénario ne dit donc rien de la moyenne distance pour un
  rover qui roule ; il mesure le prix des changements.
- Le temps de refixation après un changement de tuile est court quand l'atmosphère le permet
  (10 à 20 s en médiane), mais peut atteindre 4 à 10 minutes ; d'où la marge, et le retour au flux
  de la tuile seulement après 10 minutes de calme.

### 3.6 Réseau mêlé (familles F9P, UM980, mosaic simulées)

Variante `parc` du banc (mesuré, moyenne distance, 12 passages) : maîtresse et rover de la
famille F9P (GPS L1 + L2C, Galileo E1 + E5b), deux bases de la famille UM980 (GPS L1 + L2 P(Y) +
L5, Galileo E1 + E5a + E5b), une de la famille mosaic (L2 P(Y) **et** L2C), un biais de code tiré
par famille, satellite et bande (15 cm d'écart-type). Aucun cloisonnement : le même réseau sert
tout le monde.

| Voie | Fixées | Fausses (nettes) | Plan méd. / 95 % (mm) | Hauteur méd. / 95 % (mm) | Départs sans fixation |
|---|---|---|---|---|---|
| A | 55,2 % | 0 (0) | 14,2 / 26,4 | 18,2 / 47,0 | 36 sur 72 |
| B | 55,3 % | 1 303 (0) | 26,0 / 43,7 | 31,5 / 83,3 | 28 sur 72 |
| C | 57,8 % | 543 (0) | 19,4 / 36,7 | 31,9 / 80,2 | 24 sur 72 |
| E (11 passages notés) | 64,8 % | 87 (2) | 14,8 / 30,0 | 20,7 / 60,3 | 18 sur 66 |
| F, rover à 6 km (11) | 71,4 % | 87 (2) | 14,5 / 29,3 | 20,0 / 58,1 | 13 sur 66 |
| Fs, rover à 3 km (11) | 55,5 % | 542 (455) | 17,4 / 45,5 | 34,3 / 105,5 | 24 sur 66 |
| Fs, rover à 6 km (11) | 31,3 % | 479 (409) | 17,8 / 65,0 | 37,4 / 153,2 | 31 sur 66 |

- **Deux tirages sur trois** (passages 1 et 3), le réseau mêlé est servi presque comme le réseau
  d'une seule famille : E et F à 84-94 % fixées, aucune fixation fausse sauf deux cas agités (9 et
  78). vbsd fait lui aussi presque comme avant, avec ses fixations fausses.
- **Sur le troisième tirage** (passage 2), le biais de code entre familles empêche le cœur de fixer
  les liaisons entre familles : 0 à 6 % des époques sont servies, refus `PEU`. Le rover de F est
  alors renvoyé à la base la plus proche (17 à 35 % fixées, sans fixation fausse), d'où F au-dessus
  de E (le banc compte comme non fixée une époque que E ne sert pas). vbsd ne fixe que 0 à 8 %.
- **Le flux partagé souffre davantage du mélange** (Fs) : la station virtuelle reprend les mesures
  de la base d'ancrage (la base du triangle la plus proche du point), et au centre d'une tuile
  cette base peut être d'une autre famille que le rover. Mesuré : à 6 km, l'ancre est la base
  mosaic, et ses biais de code passent dans le flux (31 % fixées, 479 fausses). La station
  personnelle, elle, est ancrée sur la base la plus proche du rover. Piste non faite : ancrer
  chaque tuile sur une base de la famille la plus fréquente de ses abonnés, ou corriger les biais
  de code entre familles dans le cœur.
- Le non-cloisonnement ne crée pas de fixation fausse dans notre moteur : quand les familles ne
  s'accordent pas, il refuse (et le rover passe à la base la plus proche).

### 3.7 Coût : processeur et mémoire

Mesuré en x86 (`tuiles.py charge`) : machine virtuelle Intel Xeon à 2,1 GHz, 4 processeurs
partagés, un seul fil de calcul. Réseau simulé de 25 bases (grille 5 × 5 de 28 km, 112 × 112 km),
1 Hz, 15 minutes de chauffe puis 300 époques mesurées ; rovers fixes tirés au hasard dans le
maillage ; un processus par cas (mémoire maximale propre). Le cœur réseau (le même dans tous les
cas, une fois pour tout le réseau) coûte 1,4 à 1,8 ms par époque.

| Rovers | Service | Tuiles occupées | Stations fabriquées par seconde | Temps de calcul par seconde (cœur + fabrication) | Rovers servis | Mémoire max. |
|---|---|---|---|---|---|---|
| 10 | E, une station par rover | – | 10 | 4,3 ms | 10 | 127 Mo |
| 10 | Fs, tuiles de 10 km, sans contrôle | 10 | 9 | 4,2 ms | 9 | 127 Mo |
| 10 | F, tuiles de 10 km, contrôle de pente | 10 | 10 (dont 9 personnelles) | 4,5 ms | 10 | 127 Mo |
| 100 | E | – | 100 | 29 ms | 100 | 128 Mo |
| 100 | Fs, 10 km | 47 | 38 | 12 ms | 89 | 128 Mo |
| 100 | Fs, 20 km | 18 | 11 | 4,8 ms | 78 | 128 Mo |
| 100 | F, 10 km, contrôle de pente | 47 | 96 à 99 (dont 82 à 94 personnelles) | 29 ms | 100 | 128 Mo |
| **1 000** | **E** | – | 1 000 | **286 ms** | 1 000 | 129 Mo |
| 1 000 | **Fs, 10 km** | 67 | 45 | **15 ms** | 900 | 128 Mo |
| 1 000 | Fs, 15 km | 33 | 23 | 8,7 ms | 959 | 128 Mo |
| 1 000 | Fs, 20 km | 22 | 11 | 4,8 ms | 783 | 128 Mo |
| 1 000 | **F, 10 km, contrôle de pente** | 67 | 909 à 981 (dont 866 à 949 personnelles) | **271 ms** | 1 000 | 132 à 135 Mo |
| 1 000 | F, 3 km, contrôle de pente | 460 | 488 (calme) à 796 (agitée) | 145 à 226 ms | 1 000 | 131 à 132 Mo |

(Les deux atmosphères, calme et agitée, donnent les mêmes temps à ±10 %, sauf pour F avec
contrôle, dont le nombre de stations personnelles dépend de l'atmosphère ; tableau complet par
`tuiles.py charge --tableau`.)

- **Une station virtuelle coûte 0,28 à 0,29 ms** à fabriquer et encoder (interpolation, géométrie,
  MSM7). Le VRS (E) coûte donc 0,29 ms par rover et par seconde : **29 % d'un cœur pour 1 000
  rovers** à 1 Hz.
- **Sans contrôle de pente** (Fs), le coût suit le nombre de tuiles occupées : **19 fois moins que
  E** à 1 000 rovers avec des tuiles de 10 km, 60 fois avec 20 km. Mais une tuile dont le centre est
  hors du maillage (bord du réseau) n'est pas servie : 10 % des rovers à 10 km, 22 % à 20 km sont
  renvoyés à la base la plus proche alors qu'ils sont eux-mêmes dans le maillage.
- **Avec le contrôle de pente**, à 10 km, presque tous les rovers ont leur propre station : **le
  coût est celui de E** (271 contre 286 ms). Avec des tuiles de 3 km, le partage économise 20 à
  50 % pour 1 000 rovers sur ce réseau (8 rovers pour 100 km²), rien pour 100 rovers.
- **Mémoire** : 124 à 135 Mo dans tous les cas, dont l'essentiel est le banc lui-même (les 25
  fichiers de bases gardés en mémoire) ; un millier d'abonnés ajoute 4 à 8 Mo, une station
  personnelle quelques kilo-octets.
- **Débit vers les rovers** : le même dans tous les cas (environ 340 octets par rover et par
  seconde) : chaque rover reçoit son flux.

**Raspberry Pi 5** (déduit, non mesuré) : un cœur Cortex-A76 à 2,4 GHz fait, sur ce genre de
calcul en virgule flottante, environ 2 à 3 fois moins qu'un cœur x86 récent (ordre de grandeur des
comparatifs publics à un seul fil ; **supposé** pour ce code). D'où, pour 1 000 rovers à 1 Hz :
E ou F avec contrôle, 0,6 à 0,9 seconde de calcul par seconde, presque un cœur entier sur quatre ;
Fs avec des tuiles de 10 km, 30 à 45 ms ; le cœur réseau d'un réseau de 25 bases, 3 à 5 ms.
**Protocole pour le mesurer** sur le Pi (avec l'accord du propriétaire, hors du serveur d'essai et de la station d'essai
jusqu'au 18/12) : `cargo build --release -p gnss-vrs -p rtkc-hub --bin gnss-vrs --bin gnss-sim`
sur le Pi (ou compilation croisée `aarch64`), puis `python3 bench/vbs-alternative/tuiles.py charge
--travail DOSSIER --outils outils.json --rovers 10,100,1000`, les autres services arrêtés ; relever
`charge.json` et le comparer au tableau ci-dessus.

## 4. Ce qui est mesuré, déduit, supposé

- **Mesuré** (simulation, banc de #264) : toutes les voies A, B, C, E, F*d*, Fs*d*, Fb*d* par cas et
  par passage ; le rover qui roule ; la pente du champ et son lien avec les fixations fausses ;
  le coût processeur et mémoire en x86, sur une machine virtuelle partagée.
- **Déduit** : les chiffres « par taille de tuile » (moyennes des voies F*d* pondérées par la
  surface de l'hexagone) ; le nombre de tuiles occupées pour un nombre de rovers donné quand il
  n'est pas mesuré ; la projection sur Raspberry Pi 5.
- **Supposé** : que les récepteurs réels (F9P, UM980, mosaic…) tolèrent, comme le rover du banc,
  environ 2 mm d'ionosphère par kilomètre de ligne de base (ordre de grandeur courant ; leurs
  réglages internes ne sont pas publiés) ; que le terrain d'une tuile est à la hauteur du modèle
  numérique au centre ; que l'atmosphère simulée « agitée » ressemble à un jour perturbé de nos
  latitudes (gradient de 3 à 4 TECU par 100 km et onde de 0,6 TECU sur 140 à 160 km).

## 5. Limites

- **Simulation seulement** : rien n'a pu être rejoué sur le RGP (§ 6). Le simulateur donne une
  vérité exacte ; il ne dit pas ce que valent de vraies bases, de vraies antennes, un vrai
  multitrajet.
- **Un seul rover d'évaluation** (celui du dépôt). Un récepteur dont le filtre accorde plus de
  liberté à l'ionosphère supporterait des tuiles plus grandes ; un autre moins. Le seuil de 2 cm
  est réglable et devra être revu sur données réelles, avec la station témoin.
- **B et C notées à la position exacte du rover** (comme dans #264) : c'est leur meilleur cas. Le
  VBS de vbsd sert lui aussi un point par zone en service ; ses rovers y sont plus loin de la
  station virtuelle que dans ce banc, ce qui ne peut que dégrader B et C.
- **Rover qui roule** : un seul parcours, à moins de 20 km des bases ; il mesure le prix des
  changements de référence, pas la moyenne distance.
- **Coût** : machine virtuelle partagée avec un autre chantier qui compilait du Rust ; les temps
  sont des ordres de grandeur (à ±30 %). Bande passante : un flux par rover dans tous les cas
  (le partage porte sur la fabrication, pas sur l'envoi).
- **Rien n'est branché** : ni le caster, ni le hub ; le service par tuiles n'a jamais servi un vrai
  rover.

## 6. Données réelles : marche à suivre depuis le PC du propriétaire

Le serveur `rgpdata.ign.fr` n'a pas répondu depuis la machine de travail (refus du mandataire
réseau, un seul essai le 19/11/2026). Depuis un PC qui le joint, avec le dépôt à jour (branche de
cette PR) et Rust installé :

```bash
# 1. Les programmes.
cargo build --release -p gnss-vrs -p rtkc-hub --bin gnss-vrs --bin gnss-ppp

# 2. Un jour public du RGP (Licence Ouverte de l'IGN, à citer : « Réseau GNSS permanent, IGN »),
#    fichiers journaliers à 30 s, au plus 20, un à la fois, 30 s d'écart, arrêt au premier
#    refus (403 ou 429). Le script du dépôt respecte déjà ces règles.
python3 bench/vrs/telecharger.py --help

# 3. La station virtuelle d'une tuile, pour une station réelle prise comme rover (CIBLE), le
#    centre de sa tuile à D km vers le nord, sur les fichiers du jour :
target/release/gnss-vrs tuiles fabrique --donnees DONNEES --jour 2026-285 --reseau rgp \
    --cible CIBLE --taille-km 10 --decalage-km D --azimut-deg 0 --hauteur H_SOL \
    --sortie F.obs --sortie-perso P.obs --etats etats.csv
#    (H_SOL : hauteur ellipsoïdale du sol au centre de la tuile ; la commande l'écrit aussi.)

# 4. Le rover : la station réelle, contre le centre annoncé (ligne « centre : X,Y,Z »).
target/release/gnss-ppp ppk --base-obs F.obs --rover-obs DONNEES/2026-285/CIBLE.rnx \
    --nav DONNEES/2026-285/nav.rnx --base-pos X,Y,Z --csv F.csv
```

À 30 s, la fixation n'a pas le même sens qu'à 1 Hz (le banc l'a montré pour le VRS, voir
`docs/vrs/repetition-temps-reel.md`) ; les fichiers à 1 s du RGP (tranches de 15 minutes) se
rejouent de la même façon après `gnss-vrs repetition fusionner`. **Non essayé** : écrit d'après le
code, à vérifier au premier passage. vbsd (voies B et C) se lance sur les mêmes fichiers avec la
commande du `README.md` du banc. Jamais RESIF, jamais crtk.net.

## 7. Décisions pour le propriétaire

1. **Quel service proposer** :
   - (a) le **VRS par rover** (E) comme service principal : le plus sûr, et son coût reste modeste
     (§ 3.7) ;
   - (b) le **VBS RTK Community sûr** (réglage par défaut de ce mode) : même qualité que le VRS, avec
     partage seulement pour les rovers proches du centre d'une tuile (intéressant pour des rovers
     groupés : flotte d'une exploitation, chantier) ;
   - (c) le **VBS économe** (`--ecart-max-m aucun`) : une station par tuile pour tous, coût
     minimal, 8 fois plus de fixations fausses que le VRS (mais moins que vbsd). À n'envisager que
     si le processeur devient la limite.
   Recommandation de l'agent : (a), et (b) en option par point de montage.
2. **Le seuil de 2 cm** et le diagnostic « 2 à 3 km » sont tirés de la simulation et d'un seul
   rover d'évaluation. À confirmer sur données réelles (§ 6) et par la station témoin avant tout
   service.
3. **Hauteur du sol par tuile** : accord pour ajouter une table tirée d'un modèle de terrain public
   (RGE ALTI de l'IGN, Licence Ouverte).
4. **Caster** : point de montage `VBS`, une connexion par rover (simple) ou par tuile (plus
   économe, demande de changer le caster) : à décider, avec l'auteur du caster pour la seconde.
5. **Réseau mêlé** : ancrer les tuiles sur la famille de leurs rovers, ou corriger les biais de
   code entre familles dans le cœur (piste du § 3.6) : chantier à ouvrir ou non.
6. **Fusion** : cette PR contient #264 ; à fusionner après #264.

## Sources

- L. Wanninger, « Introduction to Network RTK », IAG Working Group 4.5.1, 2004 ; et
  « Ionospheric disturbance indices for RTK and network RTK positioning », *Proceedings of ION
  GNSS 2004*, Long Beach, p. 2849-2854.
- U. Vollath, A. Buecherl, H. Landau, C. Pagels, B. Wagner, « Multi-base RTK positioning using
  Virtual Reference Stations », *Proceedings of ION GPS 2000*, p. 123-131 ; H. Landau, U. Vollath,
  X. Chen, « Virtual Reference Station Systems », *Journal of Global Positioning Systems* 1(2),
  2002, p. 137-143.
- G. Wübbena, A. Bagge, G. Seeber, V. Böder, P. Hankemeier, « Reducing distance dependent errors
  for real-time precise DGPS applications by establishing reference station networks »,
  *Proceedings of ION GPS 1996* ; G. Wübbena, A. Bagge, M. Schmitz, « RTK networks based on Geo++
  GNSMART : concepts, implementation, results », *Proceedings of ION GPS 2001*.
- H.-J. Euler, C. R. Keenan, B. E. Zebhauser, G. Wübbena, « Study of a simplified approach in
  utilizing information from permanent reference station arrays », *Proceedings of ION GPS 2001*
  (concept maître-auxiliaires, messages RTCM 1014 à 1017).
- G. Fotopoulos, M. E. Cannon, « An overview of multi-reference station methods for cm-level
  positioning », *GPS Solutions* 4(3), 2001, p. 1-10 ; C. Rizos, « Network RTK research and
  implementation : a geodetic perspective », *Journal of Global Positioning Systems* 1(2), 2002.
- RTCM Standard 10403.3, *Differential GNSS Services – Version 3* (messages 1005, 1006, 1008,
  1033, MSM).
- P. J. G. Teunissen, « The least-squares ambiguity decorrelation adjustment », *Journal of
  Geodesy* 70, 1995 (LAMBDA, utilisé par le cœur et par le rover du banc).
- K. Sahr, D. White, A. J. Kimerling, « Geodesic discrete global grid systems », *Cartography and
  Geographic Information Science* 30(2), 2003, p. 121-134 ; Uber, « H3 : hexagonal hierarchical
  geospatial indexing system », 2018 (h3geo.org) ; A. Patel, « Hexagonal Grids », Red Blob Games,
  2013.
- G. P. Pollini, « Trends in handover design », *IEEE Communications Magazine* 34(3), 1996,
  p. 82-90.
- IGN, RGE ALTI et Réseau GNSS permanent (Licence Ouverte Etalab 2.0).
