# PPP-RTK régional : résultats du banc

Mission un agent, suite, partie 1 (`note de travail interne`). Tout est **simulé** : le banc est
celui de VBS+ (`c_port/vbs-plus/banc/`), mêmes réseaux, mêmes scénarios, même rover d'évaluation.
Code : `c_port/ppp-rtk/`. Règle reprise de VBS+ : une idée n'est gardée que si le banc montre un
gain **sans aucune fausse fixation de plus**, passage par passage.

| Sujet | État |
|---|---|
| Modèle régional d'atmosphère (`pr_modele`) | fait, 5 essais (§ 2) |
| État du réseau et station virtuelle d'état (`pr_etat`) | fait, essais de bout en bout (§ 3) |
| Messages du flux, encodés et relus, fuzz du lecteur (`pr_message`) | fait (§ 4) |
| Station d'état comme régime du VBS+ (au-delà de 50 km, trous, bord), continuité | branchée au banc (§ 5) ; **campagne faite (§ 6) : bonne par temps calme (0 % → 84 % d'époques fixées dans un trou, sans fausse fixation), des fausses fixations de plus par atmosphère troublée : mesurée, non retenue par défaut, livrée éteinte** |
| Rover PPP-RTK d'évaluation (un rover qui lit le flux d'état lui-même) | pas fait (§ 8) |

## 1. Ce que c'est

Le VBS+ corrige en **espace des observations** : pour chaque rover, il recopie les mesures d'une
base d'ancrage et y ajoute ce que le réseau a mesuré entre les bases voisines. Le PPP-RTK passe par
un **état** valable pour toute la région :

- pour chaque satellite, un terme d'horloge, et un terme de phase et de code par signal ;
- l'ionosphère de chaque satellite sur la région (un plan, plus ce que le plan n'explique pas à
  chaque station) ;
- la troposphère (le retard humide de chaque station) ;
- l'incertitude de chaque correction.

Deux façons de s'en servir :

1. **diffuser l'état** à tous les rovers (un seul flux pour toute la région) ;
2. **fabriquer une station virtuelle depuis l'état**, à la position du rover : des observations
   RTCM, comme celles du VBS+. C'est le point imposé par le propriétaire : l'UM980 n'accepte pas de
   corrections d'atmosphère régionales en espace d'état, il lui faut des observations.

La station virtuelle d'état n'a pas de base d'ancrage : toutes les bases y entrent. Elle existe là
où le VBS+ n'a ni triangle ni plan à proposer : à plus de 50 km de toute base, dans un trou, au bord
du réseau.

Spécification lue : branche `travail/ssr-regional-integrite` (`docs/ssr/modele-regional.md` et la
crate `gnss-ssr-regional`). Ce n'est pas un portage ligne à ligne. Différence principale : en Rust,
chaque station mesure son atmosphère par un PPP à position imposée, avec des produits précis
(orbites, horloges, biais du centre CODE) ; ici, il n'y a pas de produits précis dans le banc, et
l'état se tire des mesures des bases mises au **niveau commun des ambiguïtés** du VBS+
(`vp_niveau`). Les erreurs d'orbite et d'horloge radiodiffusées vont dans le terme d'horloge de
chaque satellite, qui joue le rôle de la correction d'horloge SSR.

## 2. Le modèle régional d'atmosphère (`pr_modele`)

Repris de la spécification, converti en mètres (1 TECU = 16,2 cm sur L1) :

| Élément | Règle |
|---|---|
| Ionosphère d'un satellite | plan sur la position (valeur, pente nord, pente est), ajusté sur les stations qui portent le satellite ; un décalage par station et par constellation (biais du récepteur) estimé avec les plans ; résidu de chaque station interpolé en distance inverse (rayon de 5 km) |
| Contrôle des résidus | une mesure à plus de 4 écarts-types et de 2,4 cm de l'accord : la station dont le retrait laisse les autres d'accord est écartée pour ce satellite ; avec quatre stations ou moins, le satellite n'est pas servi |
| Troposphère | retard humide de chaque station, ramené à une hauteur commune ; chez l'utilisateur, plan local (portée de 30 km) |
| Incertitude | fermeture : chaque station est retirée et prédite par les autres ; plafonnée près d'une station (3,2 mm + 0,5 mm/km pour l'ionosphère, 5 mm + 0,5 mm/km pour la troposphère) ; augmentée hors de l'enveloppe des stations (0,8 et 1 mm par km) |
| Refus | un satellite dont l'incertitude ionosphérique dépasse 4,9 cm (0,3 TECU) n'est pas rendu ; la station entière si la troposphère dépasse 3 cm |

Essais (`t_modele`, 5) : un champ plan est rendu au dixième de millimètre, et son incertitude suit
la distance ; une bosse de 3 cm sur un satellite passe dans les résidus et se lit dans la
fermeture ; une station fautive de 10 cm est écartée pour son satellite (sept stations), le
satellite n'est pas servi avec quatre ; la troposphère est rendue à la hauteur de l'utilisateur ;
enveloppe et cas limites.

## 3. L'état du réseau et la station virtuelle d'état (`pr_etat`)

**Estimation**, à chaque époque, sur toutes les bases utilisables :

1. mesure moins modèle de chaque signal (distance à la position connue de la base, horloge
   radiodiffusée du satellite, troposphère du modèle), l'entier du niveau commun retiré de la phase ;
2. par satellite et par base, deux combinaisons : sans ionosphère (part non dispersive) et sans
   géométrie (ionosphère oblique) ; toutes les bases prennent, pour chaque satellite, la paire de
   fréquences de la base pivot ;
3. part non dispersive = terme du satellite + horloge de la base (nulle au pivot) + retard humide de
   la base × fonction de projection ; une mesure en désaccord (4 écarts-types et 2 cm) est écartée ;
4. ionosphère : le modèle régional du § 2 ;
5. terme de phase et terme de code de chaque signal : ce qui reste, commun à toutes les bases.

**Station virtuelle d'état** à une position : modèle à cette position, plus les termes du
satellite, plus l'atmosphère du modèle régional à cette position. Elle porte l'horloge et les biais
de récepteur de la base pivot ; ses phases sont au niveau commun des ambiguïtés, comme celles du
VBS+ : la session du rover tient donc la continuité quand on passe d'une station du VBS+ à celle-ci.

Deux défauts trouvés en écrivant l'essai de bout en bout, corrigés avant toute mesure :

- la station virtuelle était calculée à l'heure nominale alors que l'état porte l'horloge du pivot
  (60 à 120 microsecondes dans le banc, soit jusqu'à 8 cm par satellite) : elle est maintenant
  calculée à l'instant vrai du pivot ;
- les termes de code étaient faux de 100 à 300 m sur un satellite par époque (moyennes alternées qui
  ne convergeaient pas avec la référence imposée au pivot) : la référence est posée après la
  convergence.

Essais de bout en bout (`t_etat`, sur la scène simulée du banc, rover parti à froid à 900 s, 600
époques) :

| Scène | Époques servies | Fixées | Fausses fixations | Pire erreur en plan / en hauteur | Incertitude ionosphérique annoncée (pire satellite) |
|---|---|---|---|---|---|
| Rover à 12,5 km de la base centrale, réseau de 30 km, temps calme | 600 | 398 | 0 | 2,0 cm / 3,0 cm | 0,7 cm |
| **Rover dans un trou, à 53 km de toute base** (réseau de 95 km sans base centrale), temps calme | 600 | **407** | **0** | 2,1 cm / 2,2 cm | 4,1 cm |

Dans le trou, le VBS+ ne sert que le code (aucune fixation possible, `vbs-plus/resultats.md` § 6).

## 4. Les messages du flux (`pr_message`)

| Contenu | Message | Résolution |
|---|---|---|
| Horloge de chaque satellite | IGS SSR « clock » (RTCM 4076), un par constellation | 0,1 mm |
| Biais de code par signal | IGS SSR « code bias » | 1 cm |
| Biais de phase par signal, avec compteur de discontinuité | IGS SSR « phase bias » | 0,1 mm |
| En-tête d'époque : heure, pivot, terme commun et décalage ionosphérique par constellation, centre et stations du réseau | privé, numéro provisoire 4090, sous-type 1 | flottants, 0,1 m pour les stations |
| Ionosphère de chaque satellite : plan, résidu par station, fermeture | privé 4090, sous-type 2 | 0,1 mm ; pentes 10⁻⁷ m/km |
| Troposphère : retard humide par station, hauteurs, fermeture ; fin d'époque | privé 4090, sous-type 3 | 0,1 mm |

Aucun message normalisé ouvert ne porte un modèle ionosphérique régional par satellite : d'où les
trois messages privés. Leur numéro (4090) est **provisoire** ; il est à remplacer avant toute
diffusion.

**Mise à l'échelle.** L'état porte des constantes arbitraires (entiers du niveau commun, horloge du
pivot) bien plus grandes que la portée des champs. Le diffuseur les fige une fois par satellite, à
sa première époque ou quand sa série de phase change : un décalage d'horloge, une constante de
l'ionosphère, un nombre entier de cycles par signal. Ce qui est transmis est borné et continu ; ce
qui est retiré est constant (un entier de cycles, ou un terme commun transmis dans l'en-tête). Quand
une série change, le compteur de discontinuité du signal avance.

Essai `l_etat_passe_par_les_messages_du_flux_et_sert_le_rover_de_la_meme_facon` (600 époques) :

- 600 époques relues sur 600, aucun message illisible, aucun satellite hors de la portée des champs ;
- la station fabriquée depuis l'état relu vaut celle de l'état direct à un **entier de cycles près**
  par signal (constant tant que le compteur ne bouge pas), **0,001 cycle** près pour la phase et
  **5 mm** près pour le code ;
- le rover servi par l'état relu fixe exactement autant (398 époques, aucune fausse fixation).

**Débit** : 1 138 octets par seconde pour toute la région (12 satellites, sept stations), quel que
soit le nombre de rovers. Une station virtuelle (VBS+ ou d'état) coûte 374 à 600 octets par seconde
**par rover** (`vbs-plus/resultats.md` § 8.2). Le flux d'état est donc plus léger dès le troisième
rover.

Fuzz du lecteur (`fz_message`) : 400 000 entrées en 20 s, octets bruts ou charges mises en trames à
CRC juste, aucun plantage.

## 5. La station d'état comme régime du VBS+ (premières mesures)

La station d'état est une voie du banc de VBS+ (`--ppp-rtk secours` ou `--ppp-rtk partout`). Sans
l'option, le banc est identique au bit près à celui de VBS+ (passage rejoué).

- **En secours** : elle n'est essayée que là où le VBS+ n'a ni triangle, ni plan des bases, ni
  proximité à proposer ; elle n'est servie que si au moins sept satellites passent le contrôle
  d'incertitude ; elle n'est pas essayée quand la garde de courbure du VBS+ a refusé sa propre
  station virtuelle (`--ppp-rtk-malgre-garde` pour l'essayer quand même).
- **Partout** : à la place de la station virtuelle du VBS+.

Premiers passages (temps calme, graine 1, une heure, quatre rovers) :

| Passage | VBS+ livré | Avec la station d'état |
|---|---|---|
| Trou d'un réseau de 95 km (pas de base centrale), rovers à 50–75 km de toute base | 0 % d'époques fixées (code seul), 0 fausse fixation | **84,1 %**, 0 fausse fixation (en secours) |
| Même trou, rover à 75–100 km | 0 %, 0 | **88,6 %**, 0 (en secours) |
| Réseau de 30 km, rovers de 2,5 à 17 km | 86,7 %, 0 | 87,0 %, 0 (partout) |

Incertitude ionosphérique annoncée dans le trou : 6,7 mm en médiane, 4,9 cm pour le pire satellite
rendu (la limite) ; 263 satellites-époques refusés pour incertitude sur 14 400 époques-rover.

**Continuité au changement de régime** (essai
`du_triangle_a_la_station_d_etat_et_retour_le_rover_reste_fixe`) : rover à 53 km de la base
centrale d'un réseau de 95 km ; elle se tait 200 s. VBS+ livré : les bases restantes sont à plus de
50 km, le rover ne reçoit plus que le code, change de référence et perd ses époques fixées. Avec la
station d'état en secours : le rover passe du triangle à la station d'état puis revient, **sans
redémarrer** (0 changement de référence) et avec **au moins 150 époques fixées de plus** sur 600,
sans fausse fixation. La position annoncée ne change pas, et les phases restent au niveau commun des
ambiguïtés : c'est la session du rover (`vp_session`) qui tient la continuité, comme pour un
changement d'ancre du VBS+.

La campagne complète est au § 6. **Aucun réglage n'est livré activé** : `etat_mode` vaut 0 par défaut.

## 6. La campagne : la station d'état comme régime de secours

Règle de la mission : un réglage n'est gardé que s'il apporte un gain **sans une fausse fixation de
plus, passage par passage**. Référence : le VBS+ tel que livré (189 passages).

### 6.1 Verdict

- **Par temps calme, la station d'état fait ce qu'on attend d'elle.** Dans un trou du réseau, à
  plus de 50 km de toute base, le rover passe de 0 % à **84–85 % d'époques fixées, sans aucune
  fausse fixation** (9 passages) ; au bord du réseau, 74,7 % → 79,0 %, et 71 fausses fixations
  → 0.
- **Par atmosphère troublée, elle ajoute des fausses fixations.** Dans un trou : 0 → 424 par fort
  gradient, 7 → 639 par ionosphère agitée. Au bord : 6 → 313 et 122 → 301.
- **Verdict : mesurée, non retenue comme réglage par défaut.** Le code est livré, **éteint**
  (`etat_mode` vaut 0) ; trois façons de l'engager ont été mesurées, aucune ne passe la règle
  partout.

### 6.2 Trois façons de l'engager

| Campagne | VBS+ livré | Secours (`--ppp-rtk secours`) | Secours seulement là où le repli est dégradé (`--ppp-rtk loin`) |
|---|---|---|---|
| Banc, 99 passages | 71,1 % / 520 | 77,4 % / 602 ; **7 passages moins bons** (multitrajet : 8 → 75, 90 → 102, 36 → 45…), 4 meilleurs | **76,8 % / 520 ; aucun passage ni aucune tranche moins bons**, 61 passages identiques au bit près |
| Trous et bords, 36 passages | 24,2 % / 206 | 51,0 % / 1 677 ; **22 passages moins bons**, 2 meilleurs | voir ci-dessous (avec une garde d'incertitude) |
| Sites réels, 54 passages | 60,4 % / 372 | 74,5 % / 654 ; **6 passages moins bons** (tous par ionosphère agitée), 4 meilleurs | non mesuré |

(Époques fixées / fausses fixations de la voie VBS+.)

**Sur le banc, « secours » échoue pour une raison simple** : par multitrajet, le VBS+ perd son
triangle quelques secondes ; la station d'état le remplace à la place d'une base seule, et le rover
garde au retour des entiers faux (dans le pire passage, 68 époques servies par la station d'état, et
75 fausses fixations au lieu de 8 : 23 pendant ces époques, 52 après le retour du triangle). Le mode « loin » ne remplace que le
mode dégradé (base utilisable la plus proche au-delà de 50 km : code seul ou rien) : **sur le banc,
c'est un gain net** (5,7 points d'époques fixées de plus, pas une fausse fixation de plus). C'est
le cas d'une base écartée ou muette dans un grand réseau : un passage `derive`, réseau de 95 km,
25,2 % → 85,4 % d'époques fixées.

**Dans un trou permanent, « loin » ne suffit pas.** Deux gardes d'incertitude ont été ajoutées et
mesurées (36 passages chacune) :

| Trous et bords | Époques fixées / fausses fixations | Passages moins bons |
|---|---|---|
| VBS+ livré | 24,2 % / 206 | — |
| `loin`, satellite refusé au-delà de 15 mm d'incertitude ionosphérique | 37,3 % / 448 | 6 (trous par fort gradient : jusqu'à 0 → 103) |
| `loin`, station d'état refusée si l'incertitude médiane dépasse 8 mm | 31,4 % / 235 | **2** (trou de 60 km par fort gradient : 0 → 3 et 0 → 26) |

### 6.3 Par lieu et par atmosphère (36 passages)

| Lieu, atmosphère | VBS+ livré | Secours | `loin` + 15 mm | `loin` + médiane 8 mm |
|---|---|---|---|---|
| Trou, calme | 24,6 % / 0 | **84,7 % / 0** | 84,9 % / 0 | 64,4 % / 0 |
| Trou, gradient | 8,3 % / 0 | 65,9 % / 424 | 21,3 % / 240 | 9,0 % / 29 |
| Trou, agitée | 0,5 % / 7 | 4,9 % / 639 | 0,5 % / 9 | 0,5 % / 7 |
| Bord, calme | 74,7 % / 71 | **79,0 % / 0** | 74,7 % / 71 | 74,7 % / 71 |
| Bord, gradient | 25,8 % / 6 | 53,1 % / 313 | 25,8 % / 6 | 25,8 % / 6 |
| Bord, agitée | 17,6 % / 122 | 17,9 % / 301 | 17,6 % / 122 | 17,6 % / 122 |

Par tranche de distance à la base la plus proche, trous par temps calme : 50–75 km, 0 % → 83,9 % ;
75–100 km, 0 % → 85,0 % ; en deçà de 50 km, inchangé (85,2 % et 87,1 %). Aucune fausse fixation.

### 6.4 Pourquoi, et ce que voit le rover

- **L'incertitude annoncée ne voit pas tout.** Par fort gradient, le modèle régional annonce 9 à
  13 mm d'incertitude ionosphérique dans le trou, et le rover fixe faux. Explication probable, **non
  prouvée** : l'incertitude est mesurée en prédisant chaque base par les autres ; dans un trou, les
  bases forment un anneau, et une courbure de l'ionosphère au centre de l'anneau ne se lit pas sur
  l'anneau. Aucune garde bâtie sur les seules bases ne peut alors la voir.
- **Le niveau de protection du rover ne tient pas non plus son risque avec la station d'état par
  atmosphère troublée** (36 passages en secours, `docs/rover-integrite/resultats.md`) : erreur
  vraie au-delà du rayon annoncé à 1 258 époques sur 421 191 (3 pour 1 000, pour un risque choisi
  de 1 pour 1 000), dont 75 sans alerte ; 46 époques trompeuses. Par temps calme : aucune. Le rover
  ne peut pas rattraper une incertitude que le réseau sous-estime.

### 6.5 Ce que cela laisse

- La forme demandée existe et marche : une station virtuelle en observations RTCM, fabriquée depuis
  l'état, qui garde la position annoncée et la continuité de phase au changement de régime (§ 5).
- Elle n'est **pas activée**, parce qu'elle ne passe pas la règle des fausses fixations dès que
  l'atmosphère se trouble. L'activer par temps calme seulement demanderait un indicateur d'agitation
  sûr : la médiane de l'incertitude à 8 mm en est un, **insuffisant** (2 passages sur 36).
- Pistes, non essayées : une incertitude qui grandit avec la distance à la base la plus proche (et
  plus seulement avec la fermeture) ; une station témoin dans le trou ; un indicateur d'agitation
  tiré des résidus des bases dans le temps ; et, plus simplement, **une base dans le trou**.

## 7. Comparaison

| | VRS / VBS / VBS+ (station virtuelle par rover) | PPP-RTK, flux d'état | PPP-RTK, station d'état |
|---|---|---|---|
| Débit | 374 à 600 octets/s **par rover** | 1 010 à 1 138 octets/s **pour la région** | comme une station virtuelle |
| Temps jusqu'à la première fixation (rover parti à froid) | 16 à 21 s | non mesuré (pas de rover PPP-RTK) | 16 à 20 s |
| Au-delà de 50 km de toute base, dans un trou, temps calme | VBS+ : code seul (0 %) ; base seule : 2 à 9 %, avec des fausses fixations | — | 84 à 85 % d'époques fixées, 0 fausse fixation (9 passages) |
| Même lieu, atmosphère troublée | VBS+ : code seul, 0 à 7 fausses fixations | — | 424 (gradient) et 639 (agitée) fausses fixations : **non retenu** |
| Base écartée ou muette dans un grand réseau (banc, mode `loin`) | VBS+ : 71,1 % / 520 | — | 76,8 % / 520, aucun passage moins bon |

## 8. Pas fait

- **Le rover PPP-RTK d'évaluation** (un rover qui lit le flux d'état et se positionne seul, sans
  station virtuelle) : pas fait. Le flux est encodé, relu, et l'état relu redonne la même station
  virtuelle (§ 4) ; mais la convergence d'un rover PPP-RTK proprement dit n'est pas mesurée. Le
  temps mesuré ici est celui d'un rover RTK servi par la station d'état.
- Orbites : l'état n'a pas de correction d'orbite séparée ; l'erreur d'orbite radiodiffusée va dans
  le terme d'horloge du satellite, ce qui suffit à l'échelle d'une région, pas d'un continent.
- Antennes : les bases du banc n'ont pas de modèle d'antenne ; l'état ne retire aucune calibration.
- Données réelles : rien (comme pour VBS+, tout est simulé).
- Le mode `loin` sur les sites réels, et le mode « partout » en campagne (arrêtée après 7 passages
  pour laisser la machine aux mesures ci-dessus) : non mesurés.
- Intégrité du flux au sens de la spécification (`integrite.rs` : qualité par satellite, motifs,
  indicateur diffusé) : seule l'incertitude par fermeture est portée.

## À vérifier

- Messages privés du flux (§ 4) : numéro 4090 provisoire, probablement attribué à Geo++, à remplacer
  avant toute publication.

## Références

Citées de mémoire, **à vérifier** avant toute publication (aucune connexion hors GitHub n'est
permise à cet agent) :

- J. Geng, X. Meng, A. H. Dodson, F. N. Teferle, « Integer ambiguity resolution in precise point
  positioning : method comparison », *Journal of Geodesy* 84, 2010.
- P. Hou, B. Zhang, « Decentralized GNSS PPP-RTK », *Journal of Geodesy* 97, 2023.
- K. Wang, A. El-Mowafy, W. Qin, X. Yang, « Integrity monitoring of PPP-RTK positioning ; part I :
  GNSS-based IM procedure », *Remote Sensing* 14(1), 44, 2021.

Aucune méthode commerciale brevetée n'a été consultée (ni Trimble RTX ou VRS, ni Geo++ FKP, ni
Hexagon, ni u-blox PointPerfect).
