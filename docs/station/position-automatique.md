# Position de référence corrigée par le hub : note de conception

Décision du propriétaire du 30/11/2026 (`docs/station/retours-30-11.md`, point 9) :

> Le hub corrige seul la position de référence, puis prévient. À chaque écart, il cherche d'abord
> si l'antenne a bougé (saut brusque de plus de 3 cm : heurtée ou déplacée ; dérive lente sur
> plusieurs jours : support ou sol ; écart stable dès le départ : position de départ imprécise),
> corrige quand la nouvelle position est stable, prévient (page de la Station, hub, alertes) avec
> l'ancienne et la nouvelle position et la cause probable, garde l'historique, et permet d'annuler
> la dernière correction. L'écran affiche l'état réel en une ligne : vérifiée, corrigée (avec
> « Annuler »), ou en cours d'observation.

Cette note dit ce qui existe déjà, ce qui change, et fixe les règles avant tout code. Elle ne
change rien au hub ni à la Station : le code vient dans deux PR suivantes (§ 12).

## En bref

- Le hub sait déjà mesurer l'écart d'une base (par les bases voisines et par le PPP) et sait déjà
  proposer une correction à la Station. Ce qui manque : décider seul, avec des règles sûres,
  garder l'historique, permettre d'annuler, et dire l'état en une ligne.
- La mesure qui décide est celle du **réseau des bases voisines**. Le PPP ne sert que de contrôle.
  Une base sans voisines n'est jamais corrigée seule.
- Le hub ne corrige que si la nouvelle position est **stable depuis au moins 24 heures**, si
  l'écart dépasse 2 cm en plan ou 3 cm en hauteur, et s'il reste sous un plafond de 30 cm.
- **Une correction par semaine au plus**, jamais pendant qu'un rover travaille sur la base, et la
  dernière correction s'annule d'un clic.
- C'est toujours **la Station qui applique** la correction à ce qu'elle diffuse : elle la lit sur
  le hub, comme elle lit déjà ses mises à jour. Le hub ne commande rien à distance.
- Tout est **éteint par défaut**. Les seuils viennent de bancs d'essai, pas encore d'une épreuve
  sur les séries réelles du réseau : cette épreuve est à faire avant d'allumer (§ 13).

## 1. Ce qui existe déjà

### 1.1 Deux positions pour une même base

| Position | Où | Qui s'en sert |
|---|---|---|
| Celle que la base **diffuse** (message RTCM 1005 ou 1006) | Réglage de la Station (`[pipeline.station]` de `station.toml` : `ecef` ou `llh`, `frame`, `origin`, `antenna_height_m`). La Station réécrit elle-même la 1005/1006 du récepteur avec cette position (`crates/station-core/src/pipeline.rs`) | Les rovers branchés directement sur la base |
| Celle que le hub **retient** | `bases.ref_x, ref_y, ref_z` (ECEF, mètres), avec `ref_source`, `ref_frame`, `ref_point` | Le contrôle qualité, la surveillance, les lignes de base, la station virtuelle, le PPK des rovers |

Par défaut, la position du hub est la première 1005 vue (`ref_source = rtcm1005`). Elle peut être
remplacée par une saisie de l'opérateur (`manual`), une adoption PPP (`ppp`), un alignement sur le
réseau (`réseau`), un levé absolu, ou l'ancienne correction automatique (`auto-…`, § 1.3).

Chaque changement de `ref_x, ref_y, ref_z, ref_source` ouvre une nouvelle « génération de
référence » et envoie à la Station l'événement `reference_changed` (déclencheur
`station_on_base_update`, migrations 0016 et 0024). Les 1005 successives sont gardées dans
`base_positions`.

### 1.2 La mesure de l'écart par le hub

| Méthode | Service | Tables | Ce qu'elle donne |
|---|---|---|---|
| **Lignes de base** depuis les voisines | `gnss-ppp` (superviseur RTK, `crates/hub/src/rtk.rs`) | `base_rtk` (une ligne par liaison toutes les 30 s), `base_rtk_links`, `base_rtk_state` | Position de la base vue depuis chaque voisine, écart est, nord, haut |
| **Ajustement du réseau** | `rtk::run_network`, chaque minute, sur les 30 dernières minutes | `base_network` (état), `base_network_history` (un point toutes les 10 minutes) | Déplacement de chaque base par rapport à sa position déclarée ; verdict `stable`, `moved` ou `ambiguous` ; `identifiable` dit si l'on sait quelle base a bougé |
| **PPP temps réel** | `gnss-ppp live` (`crates/hub/src/ppp.rs`) avec les corrections SSR | `base_ppp` (une ligne par minute), `base_ppp_state` | Position absolue, écart à la référence, écarts-types du filtre |

Les séries (`base_rtk`, `base_ppp`, `base_network_history`) sont gardées 30 jours
(`RETENTION_DAYS`).

### 1.3 La surveillance et l'ancienne correction automatique

`crates/hub/src/watch.rs` (hub Rust) et `c/rtkc-hub/src/watch.c`, `watch_db.c` (hub C, même
comportement, prouvé par `make compare` et les scénarios `surveillance.json` et
`moteur_surveillance.json` du banc) passent chaque minute sur toutes les bases :

- verdict par règles : `ok`, `moved` (antenne déplacée), `network`, `equipment`, `silent` ;
- seuils (`watch_config`, migration 0008) : écart soutenu 10 minutes au-delà de **5 cm**
  (`move_warn_m`), critique au-delà de **20 cm** (`move_crit_m`) ;
- actions : rétrogradation de la base, quarantaine (éteinte par défaut), retour à l'actif ;
- **une correction automatique existe déjà** (`auto_correct`, migration 0012), éteinte par
  défaut : si la base a été rétrogradée et que l'écart est le même depuis 6 heures
  (`correct_after_h`), la moyenne des solutions devient la position du hub.

Cette ancienne correction ne suffit pas à la décision du propriétaire : elle ne cherche pas la
cause, ne corrige qu'une base déjà rétrogradée (écart d'au moins 5 cm), n'a ni plafond, ni délai
entre deux corrections, ni historique, ni annulation, ne regarde pas les rovers connectés, et ne
change que la position du hub : la base continue de diffuser l'ancienne.

### 1.4 Ce que la Station sait déjà faire

- **Lire le contrôle du hub** : `GET /api/v1/station/position-check` toutes les 5 minutes
  (contrat `docs/contrat-api/09-controle-position.md`). La réponse donne des **écarts**, jamais
  de coordonnée, et `suggested_delta_enu_m` : l'écart à ajouter à la position diffusée (déplacement
  vu par le réseau, plus l'écart entre la position du hub et la 1005).
- **Appliquer la correction proposée, sur un clic** : bouton « Appliquer la correction »
  (`crates/station-core/src/correction.rs`, `correction_intent.rs`). La Station relit le contrôle,
  vérifie que l'écart est bien celui du hub (à 1,5 mm près, moins de 5 m, lecture de moins de
  10 minutes), **déclare** le changement au hub (`POST /api/v1/station/reference-change`), réécrit
  `station.toml` en gardant une copie, puis se relance et diffuse la nouvelle 1005.
- **Côté hub, après une déclaration** : la première 1005 différente devient la position du hub
  (`ref_source = rtcm1005`, déclencheur de la migration 0041) et les alertes de déplacement se
  ferment.
- **Lire les événements du hub** en lecture longue (`GET /api/v1/station/events`) ; un
  `reference_changed` fait seulement relire le contrôle.
- **Son propre « Contrôle de position »** (`pilier.rs`) : ligne de base locale depuis une autre
  chaîne, saut au-delà de 3 cm, dérive au-delà de 1,5 cm en plan ou 2,5 cm en hauteur sur
  10 minutes. Il tourne sans le hub et ne corrige rien.
- Le bouton « Reprendre la position calculée par le hub » existe dans l'écran Position, mais il
  ne prévient pas le hub (pas de déclaration) : c'est l'un des défauts du point 9.

Le port C23 de la Station (`c_port/station*`) reprend tout cela à l'identique (`st_position.c`,
`st_correction.c`, `st_intent.c`, `st_pilier.c`).

**Règle du contrat actuel** (documents 8, 9 et 11) : « la station interroge, le hub répond » ;
aucun appel du hub vers la Station, aucune commande, aucune coordonnée dans les réponses, et
« le hub n'applique jamais » l'écart suggéré. La décision du 30/11 change ce dernier point :
§ 7 dit comment, sans toucher aux trois premiers.

### 1.5 Géodésie

- Repère du réseau : `REF_FRAME`, par défaut ETRF2000, c'est-à-dire le RGF93 v2b (ETRF2000 à
  l'époque 2019.0). Une base peut déclarer un autre repère (`bases.ref_frame`).
- Passage ITRF2020 ↔ ETRF2000 : transformation à 14 paramètres (EPSG 10586), identique dans
  `crates/gnss-engine/src/frames.rs` et `espace-rover/releve/src/repere.rs`, vérifiée à 0,1 mm
  contre PROJ. L'écart entre les deux repères approche 1 m en 2026.
- Le PPP du hub calcule en ITRF2020 à l'époque de la mesure, puis **convertit dans le repère de
  la base avant toute comparaison** (`ppp::to_frame`). Il obtient l'ETRF2000 à l'époque de la
  mesure, pas à 2019.0 : les vitesses propres à la plaque ne sont pas appliquées (de l'ordre de
  1 mm par an, donc quelques millimètres).
- Point de la position (`bases.ref_point`) : point de référence de l'antenne (ARP), centre de
  phase L1 (bases qui annoncent ADVNULLANTENNA, convention Centipède) ou repère au sol. Le hub
  ramène ses solutions au même point avant de comparer.
- Aucune époque n'est gardée avec une position (`bases`, `base_positions`).

### 1.6 Ginan

Ginan 4.1.4 est prévu dans le hub pour le **SSR régional** (horloges et biais, étape 2 de
`docs/ginan-ppp-ssr-regional.md`, piloté par `deploy/failover/ginan_*`). Aujourd'hui :

- le hub **donne** à Ginan la position des bases (`crates/hub/src/ginan.rs`, fichier
  `stations.yaml`) ;
- le hub **ne lit aucune position** calculée par Ginan ; la configuration (`deploy/ginan/`) ne
  produit pas de fichier de positions, et son en-tête dit que rien n'a encore tourné ;
- `docs/outils-retenus-hub.md` prévoit de s'en servir pour la correction automatique.

### 1.7 Ce que l'on sait de la précision

Aucune mesure de la dispersion des séries **du hub en service** n'existe encore (ni PPP temps
réel, ni ajustement du réseau, ni répétabilité d'un jour à l'autre). Les chiffres connus viennent
des bancs :

| Mesure | Résultat | Source |
|---|---|---|
| Lignes de base réelles, sessions de 2 h, jusqu'à 63 km | biais 1 à 4 mm en plan ; dispersion 3 à 9 mm en plan, 5 à 23 mm en hauteur | `bench/mrtklib/resultats/lignes-de-base-20261111/` |
| Mêmes lignes | fausses fixations : jusqu'à 1 % en statique au-delà de 60 km, jusqu'à 4 % en cinématique dès 24 km | même banc |
| PPP sur 24 h (trois stations IGS) | 3 à 6 mm en plan ; hauteur : −42 à −45 mm en GPS seul, −14 à −18 mm en GPS et Galileo, +5 à +7 mm en Galileo seul ; cause du biais GPS non trouvée | `bench/mrtklib/resultats/igs-2026299/` |
| Bases immobiles, niveau d'une heure à l'autre (autre moteur : cœur réseau de VBS+, ambiguïtés fixées) | 7 mm (médiane), 16 mm (95 %), 28 mm pour la pire base | `docs/reel/resultats-2.md`, § 7.2 |

Le PPP du hub n'applique que la marée terrestre solide (ni charge océanique, ni marée polaire),
et les lignes de base supposent que les marées s'annulent entre deux bases proches.

## 2. Ce qui change

1. Un **moteur de décision** remplace l'ancienne règle des 6 heures : il lit l'historique des
   écarts d'une base et rend « ne rien faire », « observer » ou « corriger », avec la cause
   probable et la nouvelle position (§ 3 à § 5).
2. Des **garde-fous** autour de la décision (§ 6).
3. La correction est **appliquée par la Station** sans clic, si son propriétaire l'a permis (§ 7).
4. Un **historique** des positions de référence, avec l'annulation de la dernière correction (§ 9
   et § 11).
5. Une **ligne d'état** par base, la même pour le hub et la Station (§ 10).

L'ancienne correction (`auto_correct`) et la nouvelle ne tournent jamais ensemble : quand la
nouvelle est allumée, l'ancienne ne fait rien.

## 3. La mesure de l'écart

### 3.1 D'où vient la position calculée

**La mesure qui décide est l'ajustement du réseau** (`base_network_history`) :

- elle compare la base à ses voisines, par plusieurs lignes de base indépendantes ;
- elle sait dire si c'est bien cette base qui a bougé (`identifiable`) ou si l'on ne peut pas
  trancher (deux bases seulement : `ambiguous`) ;
- elle est relative : la position corrigée reste **cohérente avec les voisines**, dans leur repère
  et à leur époque (RGF93 v2b si elles y sont). Aucune vitesse de plaque n'entre en jeu.

**Le PPP sert de contrôle** : il doit ne pas contredire le réseau (§ 3.3). Il ne décide jamais
seul, pour trois raisons mesurées ou constatées : son biais de hauteur de 1 à 4,5 cm (cause non
trouvée), l'absence de charge océanique, et l'époque (ETRF2000 du jour, pas 2019.0).

**Ginan** n'entre pas dans ces PR : il ne fournit pas encore de position (§ 1.6). Quand il en
fournira, il prendra la place d'un second contrôle, dans le même tableau de points horaires, après
une épreuve sur données réelles (`AGENTS.md`, § 4 ter).

### 3.2 Repère, époque, point et incertitude

- La mesure est un **écart est, nord, haut en mètres** par rapport à la position que le hub
  retient en ce moment. La nouvelle position est cette position plus l'écart, dans le même repère
  (`ref_frame`, sinon celui du réseau) et au même point (`ref_point`).
- L'écart ne dépend pas du repère au premier ordre, **à condition que les voisines soient toutes
  dans le même repère et à la même époque**. Le hub convertit les repères déclarés ; il ne peut
  pas vérifier une époque qui n'est pas enregistrée. C'est une hypothèse d'exploitation, déjà
  écrite dans le contrat 9.
- **Incertitude** : l'ajustement ne garde aucun écart-type. Le moteur mesure donc la dispersion
  lui-même, sur les points de la fenêtre de stabilité : écart-type robuste (1,4826 × médiane des
  écarts absolus à la médiane), en plan et en hauteur. Il est gardé dans l'historique avec le
  nombre de points et la durée. Aucune précision absolue n'est annoncée.

### 3.3 Les points horaires

Le moteur ne travaille pas sur les mesures brutes mais sur **un point par heure** : la médiane
des points de l'ajustement (un toutes les 10 minutes) de cette heure, s'il y en a au moins 3.
Une heure de médiane efface les valeurs isolées ; 24 heures effacent les effets qui reviennent
chaque jour (multitrajets, troposphère, reste des marées).

Après un changement de la position du hub, **l'historique repart de zéro** : les points d'avant
se rapportaient à l'ancienne position.

### 3.4 « Stable » : la définition

La nouvelle position est stable si, sur la fenêtre de stabilité, **tout** ceci est vrai :

| Critère | Valeur | Pourquoi |
|---|---|---|
| Durée | 24 h après un saut ; 48 h pour un écart de départ ; 72 h après une dérive ou si la cause n'est pas claire | 24 h couvrent un cycle complet des effets journaliers ; plus long quand le mouvement est moins net |
| Nombre de solutions | au moins 18 points horaires sur les dernières 24 h, sans trou de plus de 6 h ; au moins 12 points par jour plus ancien | une médiane sur trop peu de points ne vaut rien |
| Dispersion | écart-type robuste d'au plus 1 cm en plan et 2 cm en hauteur | deux fois la dispersion mesurée au banc sur des lignes courtes ; au-delà, la mesure est douteuse |
| Pas de tendance | la médiane de la première moitié et celle de la seconde diffèrent de moins de 1 cm en plan et 2 cm en hauteur ; les médianes des jours de la fenêtre ne glissent pas dans le même sens de plus de 5 mm en plan ou 1 cm en hauteur | l'antenne ne bouge plus |
| Accord entre méthodes | si le PPP a au moins 12 points sur 24 h : il s'écarte du réseau de moins de 3 cm en plan et 6 cm en hauteur | garde-fou contre une erreur grossière ; la tolérance en hauteur couvre le biais connu du PPP |
| Réseau | la base est `identifiable`, avec au moins 2 voisines ; pas de mode commun en cours sur le réseau | sinon on ne sait pas qui a bougé |

Un PPP absent (base non suivie en PPP) ne bloque pas : l'historique le note.

## 4. Le classement de la cause

Le moteur découpe l'historique en **jours glissants** (jour 0 : les 24 dernières heures ; jour 1 :
les 24 heures d'avant ; jusqu'à 14 jours) et prend la médiane de chaque jour qui a au moins
12 points. Deux jours sont « au même niveau » s'ils diffèrent de moins de 1 cm en plan et 2 cm en
hauteur. Le **palier** est la suite de jours, à partir d'aujourd'hui, au même niveau que le jour 0.

| Cause | Ce que voit le moteur | Seuil | Dit au propriétaire |
|---|---|---|---|
| **Saut** | deux paliers nets, séparés par un jour de transition au plus, sans trou de données entre eux | différence d'au moins **3 cm** en plan ou en hauteur (chiffre du propriétaire, et celui du contrôle de la Station) | « antenne probablement heurtée ou déplacée » |
| **Dérive** | avant le palier, le niveau glisse de jour en jour dans le même sens, sur au moins 2 jours ; ou le palier lui-même glisse encore (plus de 5 mm en plan ou 1 cm en hauteur, toujours dans le même sens, sur au moins 3 jours) ; ou une nouvelle correction irait dans le même sens que la précédente | pas de seuil de vitesse : c'est la forme qui compte | « dérive lente : le support ou le sol bouge » |
| **Écart de départ** | tout l'historique est au même niveau, depuis le premier point | écart au-delà du seuil de correction | « position de départ imprécise » |
| **Retour** | le niveau actuel retombe sur la position d'avant la dernière correction automatique (à 1 cm en plan et 2 cm en hauteur près) | — | « l'antenne est revenue à sa place d'avant » |
| **Indéterminée** | petit déplacement sous 3 cm, changement pendant une coupure de plus de 24 h, forme irrégulière | — | « cause non établie » |

**Seuil de correction** : l'écart ne compte que s'il atteint **2 cm en plan ou 3 cm en hauteur**.
En dessous, la position est « vérifiée ». Ces valeurs sont deux à trois fois la dispersion
mesurée au banc. Pour comparaison, l'écran actuel de la Station affiche l'écart en vert sous 1 cm
en plan et 2 cm en hauteur, et en rouge à partir de 3 cm en plan.

**Dérive sous le seuil** : un écart encore sous le seuil est tout de même signalé comme « dérive
en cours » (état « en cours d'observation », rien n'est changé) quand il atteint la moitié du
seuil (1 cm en plan ou 1,5 cm en hauteur) et que le palier glisse encore (règle de la ligne
« Dérive » ci-dessus).

**Changement récent** : si les 3 dernières heures s'écartent des 24 dernières de plus du seuil
de correction, l'état passe tout de suite à « en cours d'observation », sans attendre.
Si les mesures des 24 dernières heures sont trop dispersées (§ 3.4), c'est cette raison
(« mesures trop dispersées ») qui est donnée, avant le changement récent : avec des mesures aussi
dispersées, trois heures ne disent rien.

## 5. Quand le hub ne corrige pas

Dans tous ces cas, l'état est « en cours d'observation » avec la raison, une alerte part, et
**rien n'est changé** :

| Cas | Règle |
|---|---|
| Données insuffisantes | moins de 18 points sur 24 h, trou de plus de 6 h, ou historique trop court pour la cause |
| Position pas encore stable | l'un des critères du § 3.4 manque |
| Dérive en cours | on prévient tout de suite ; on ne corrige qu'une fois le mouvement arrêté (72 h) |
| Base isolée | pas de réseau `identifiable` avec 2 voisines : le PPP seul ne suffit pas |
| Solution douteuse | réseau et PPP en désaccord, dispersion trop forte, plus de 10 % des points classés `ambiguous`, mode commun sur le réseau, ou verdict « équipement » de la surveillance (satellites en chute, trames abîmées) |
| Écart énorme | plus de **30 cm** : erreur de saisie, antenne changée de place, autre repère. En mise en service (base en validation), le plafond passe à **2 m** pour un écart de départ |
| Autre repère probable | le diagnostic existant (`ppp::frame_mismatch`) dit que la position semble exprimée dans un autre repère |
| Antenne changée | le type d'antenne annoncé (message 1033) a changé depuis moins de 7 jours : c'est l'antenne qu'il faut déclarer, pas la position qu'il faut déplacer |
| Changement déclaré | la Station a déclaré un changement de référence depuis moins de 7 jours (contrat 9) : on attend sa nouvelle 1005 |
| Correction récente | moins de 7 jours depuis la dernière correction automatique |
| Trop de corrections | déjà 2 corrections automatiques en 90 jours : le support est à vérifier sur place |
| Suspendu | la dernière correction a été annulée par une personne (§ 11) |

## 6. Les garde-fous

1. **Éteint par défaut**, un réglage général du hub ; et pour chaque Station, l'accord de son
   propriétaire (§ 7).
2. **Jamais deux corrections coup sur coup** : 7 jours au moins entre deux corrections
   automatiques d'une même base, 2 au plus en 90 jours.
3. **Plafond** : 30 cm (2 m en mise en service, pour un écart de départ seulement). Côté Station,
   le plafond local de 5 m déjà en place reste en dernier rempart.
4. **Pas pendant qu'un rover travaille** (§ 8) : la correction décidée attend qu'aucun rover ne
   soit connecté à la base. Elle n'est jamais forcée.
5. **Durée de vie** : une correction décidée mais pas appliquée au bout de 7 jours est abandonnée,
   et le moteur redécide sur des mesures fraîches.
6. **Journal complet** : chaque décision qui change l'état (observation ouverte, correction
   décidée, publiée, appliquée, abandonnée, annulée) est une ligne de l'historique, avec les
   mesures qui l'ont motivée et les seuils en vigueur.
7. **Annulation** de la dernière correction, par une personne, à tout moment (§ 11).
8. **Rien sur une base rétrogradée ou en quarantaine par une personne**, ni archivée.
9. La Station **revérifie** tout ce qu'elle applique : écart identique à celui que le hub publie,
   lecture fraîche, génération de référence attendue, plafond local.

## 7. Qui applique la correction

### 7.1 Une Station RTK Community

Le sens reste celui du contrat : **la Station interroge, le hub répond**. Le modèle est celui des
mises à jour (contrats 17 et 18) : le hub publie, la Station lit, vérifie et agit si son
propriétaire l'a permis.

1. Le moteur décide « corriger ». Le hub écrit la correction dans l'historique, à l'état
   **prête**. Sa propre position ne change pas encore.
2. Le hub attend le bon moment : aucun rover connecté à la base, Station joignable.
3. Le hub **publie** la correction : `GET /api/v1/station/position-check` porte un bloc
   `correction` (identifiant, écart est, nord, haut, cause, date, génération de référence
   attendue, date limite). Un événement `reference_correction` réveille la Station. Comme
   aujourd'hui, **aucune coordonnée** n'est envoyée : seulement un écart.
4. La Station applique **comme pour le bouton « Appliquer la correction », sans clic** : elle
   vérifie, déclare le changement (`reference-change`, motif nouveau `hub_correction`, avec
   l'identifiant de la correction), réécrit son réglage en gardant une copie, se relance et
   diffuse la nouvelle 1005.
5. Le hub voit la nouvelle 1005 : elle devient sa position (mécanisme de la migration 0041), la
   correction passe à **appliquée**, l'alerte « position corrigée » part avec l'ancienne
   position, la nouvelle et la cause.

Ainsi la position diffusée et la position du hub changent **au même moment**, et il n'y a jamais
deux vérités.

**Triple accord**, comme pour le firmware des récepteurs : le réglage général du hub ; l'accord
du propriétaire de la Station (`reference_corrections` dans la section `[hub]` de `station.toml`,
une case dans l'écran) ; la portée `reference:declare` du jeton de la Station.

### 7.2 La Station est hors ligne

La correction reste **prête**. Une alerte part après 24 heures (« correction en attente : Station
injoignable »). Au bout de 7 jours elle est abandonnée. Rien n'est appliqué d'un seul côté.

### 7.3 Une Station qui n'a pas donné son accord, ou une base qui n'est pas une Station RTK Community

Le hub ne peut rien changer à ce que la base diffuse. Au bon moment (aucun rover connecté) :

- il corrige **sa propre position** (`ref_source = auto`), ce qui remet d'aplomb ce qu'il calcule
  lui-même : contrôle qualité, station virtuelle, PPK ;
- il prévient le propriétaire, avec l'écart à saisir à la main dans sa base ;
- `suggested_delta_enu_m` porte déjà cet écart (RTKBase le lit, la Station l'affiche avec son
  bouton) ;
- l'état dit : « corrigée côté hub ; la base diffuse encore l'ancienne position ».

Quand une 1005 conforme arrive (à 5 mm près), la correction passe à **appliquée**.

## 8. Ce que voit un rover

**Rover branché directement sur la base, au moment du changement.** La Station se relance : le
flux se coupe quelques secondes. Puis la 1005 porte la nouvelle position. Le rover calcule sa
position à partir de celle de la base : **tous ses points se décalent d'un coup de l'écart
corrigé** (2 à 30 cm), dans le même sens. Selon le récepteur, la fixation tient ou se refait en
quelques secondes. Les points levés avant et après le changement ne sont plus dans le même
calage : un chantier à cheval sur la correction serait faussé de l'écart.

C'est pourquoi la correction **attend qu'aucun rover ne soit connecté à la base** (aucune session
de client sur ce point de montage depuis 10 minutes). Si des rovers restent connectés en
permanence, la correction attend ; après 24 heures une alerte le dit et propose à une personne de
choisir le moment (« Appliquer maintenant »). Le hub ne force jamais.

**Rover d'une application RTK Community.** Le hub lui envoie déjà l'événement `reference_changed`
quand la génération de référence de sa base change (`crates/hub/src/api/rover_events.rs`) : il
saura que sa base a été corrigée.

**Rover servi par la station virtuelle.** Il ne voit pas la 1005 de la base ; l'effet passe par
la position du hub, au même moment, et il est dilué entre les bases utilisées. La même attente
s'applique : pas de rover dont la base la plus proche est celle que l'on corrige.

**Enregistrements RINEX et PPK.** Les fichiers d'avant gardent l'ancienne position dans leur
en-tête ; le PPK des rovers lit la position du hub avec sa génération : l'historique permet de
retrouver la position valable à une date donnée.

## 9. Le modèle de données

Trois tables nouvelles (une migration, PR 3).

**`reference_auto_config`** (une ligne) : le réglage général `enabled` (faux par défaut) et tous
les seuils de cette note, bornés par l'API.

**`base_reference_corrections`** : l'historique, une ligne par correction ou annulation.

| Colonne | Contenu |
|---|---|
| `id`, `mountpoint`, `decided_at` | identité et date de la décision |
| `kind` | `correction` ou `annulation` |
| `author` | `hub`, ou le nom de la personne (opérateur, propriétaire) |
| `cause` | `saut`, `derive`, `depart`, `retour`, `indeterminee` |
| `state` | `prete`, `publiee`, `appliquee`, `appliquee_hub` (côté hub seulement), `abandonnee`, `annulee`, `refusee` (la Station a refusé) |
| `old_x, old_y, old_z`, `new_x, new_y, new_z` | ancienne et nouvelle position (ECEF), avec `frame` et `ref_point` |
| `de, dn, du` | l'écart est, nord, haut en mètres |
| `evidence` | les mesures : nombre de points, durée du palier, dispersion, contrôle PPP, voisines, seuils en vigueur |
| `published_at`, `applied_at`, `declaration_id` | suivi de l'application par la Station |
| `reverts`, `reverted_by` | lien entre une correction et son annulation |

Cette table n'est jamais purgée.

**`base_reference_auto`** : l'état courant de chaque base, pour la ligne d'état : `state`
(`verifiee`, `corrigee`, `observation`), `cause`, `motif`, `summary` (la phrase), l'écart mesuré,
`since`, `suspended` (corrections automatiques suspendues, par qui, quand), et la dernière
correction.

Les points horaires ne sont pas gardés : ils se recalculent depuis `base_network_history` et
`base_ppp`.

**Données personnelles** : rien de personnel ici. Une position de base n'est pas une donnée de
rover ; le nom de la personne qui annule est gardé comme les autres actions d'opérateur.

## 10. Alertes et ligne d'état

### 10.1 Alertes

Par les canaux existants (`alerts` : page du hub, courriel, Telegram, webhook, canaux du
propriétaire de la base), qui deviennent aussi des événements pour la Station :

| Clé | Niveau | Quand |
|---|---|---|
| `refauto:observation:<base>` | information ; avertissement si une personne doit agir | un écart est en observation (avec la raison) |
| `refauto:prete:<base>` | information ; avertissement après 24 h | correction décidée, en attente d'un moment sans rover ou de la Station |
| `refauto:corrigee:<base>:<n°>` | avertissement | correction appliquée : ancienne position, nouvelle position, écart, cause probable, comment annuler |
| `refauto:annulee:<base>:<n°>` | information | correction annulée, par qui |

Les alertes existantes `watch:moved` et `ppp:offset` se ferment quand la correction est appliquée.

### 10.2 La ligne d'état

Une phrase, la même partout, rendue par l'API du hub (`GET /api/v1/bases/{base}/reference` pour
le back-office ; bloc `reference_state` de `position-check` pour la Station) :

| État | Exemple |
|---|---|
| **Vérifiée** | « Position vérifiée par le hub : écart de 4 mm avec 3 bases voisines. » |
| **Corrigée** | « Position corrigée par le hub le 02/12 à 03:10 : 3,4 cm vers l'est. Antenne probablement heurtée ou déplacée. » — avec **Annuler** |
| **En cours d'observation** | « En cours d'observation : écart de 3,1 cm depuis 6 heures. Le hub attend 24 heures de mesures stables. » |
| En cours d'observation, une personne doit agir | « En cours d'observation : écart de 45 cm, trop grand pour une correction automatique. À vérifier sur place. » |

« Corrigée » reste affichée 30 jours après la correction, puis redevient « vérifiée » si les
mesures le confirment. « Annuler » reste possible tant qu'aucune autre correction n'a eu lieu.
Sans réseau ni PPP, la ligne dit : « Position non surveillée : aucune base voisine. »

## 11. L'annulation

- **Qui** : l'opérateur du hub ; le propriétaire de la base (dans le hub, et depuis la page de sa
  Station, qui relaie au hub).
- **Quoi** : la dernière correction seulement, une seule fois.
- **Correction pas encore appliquée** : elle passe à `annulee`, rien d'autre ne bouge.
- **Correction appliquée** : une ligne `annulation` rend l'ancienne position ; elle suit le même
  chemin que la correction (publiée, appliquée par la Station, ou côté hub seulement). Elle
  n'attend ni la stabilité ni le délai de 7 jours ; elle attend toujours qu'aucun rover ne soit
  connecté, sauf si la personne choisit « maintenant ».
- **Après** : les corrections automatiques de cette base sont **suspendues** jusqu'à ce qu'une
  personne les reprenne (« Reprendre la surveillance automatique »). Sans cela, le hub
  recommencerait la même correction la semaine suivante.

## 12. Découpage et preuves

| PR | Contenu | Preuves |
|---|---|---|
| 1 | cette note | — |
| 2 | le moteur de décision, pur, en C seulement (`c/rtkc-hub/src/position_auto.c`), rien de branché | une batterie de séries simulées (saut, dérive, bruit, trou de données, valeur aberrante, retour en arrière, et chaque cas du § 5) avec ses décisions attendues ; assainisseurs, valgrind et fuzz |
| 3 | le branchement dans le hub C seulement, éteint par défaut : migration, passage de la minute, publication à la Station, alertes, annulation, ligne d'état, contrats 9 et 11 amendés | essais d'intégration du hub C avec PostgreSQL et une Station simulée sur 127.0.0.1 ; `make -C c/rtkc-hub verif-integration` (sans régression des routes existantes) |
| suivante | la Station : application sans clic, écran (§ 12.1) | bancs de la Station |

**Moteur en C seulement (décision du propriétaire du 07/12/2026 : aucun Rust nouveau).** Le
moteur a d'abord été écrit en Rust et en C. La parité au bit près entre les deux a été prouvée sur
20 005 puis 100 005 séries aléatoires, avec 0 écart (commit 3948dc24, PR #74). Le Rust a ensuite été
retiré. Les décisions attendues de la batterie de séries simulées sont celles qu'il a écrites,
désormais figées. **Conséquence : la fonction ne peut être branchée que dans le hub C**, pas dans le
hub Rust.

### 12.1 Ce qu'il faudra à l'écran de la Station

- lire `reference_state` et `correction` dans `position-check` (Rust et C : `hub.rs`,
  `position.rs`, `st_hub.c`, `st_position.c`) ;
- le réglage `reference_corrections` et sa case (« Laisser le hub corriger la position ») ;
- l'application sans clic : le chemin de `correction.rs` avec le motif `hub_correction`, sans
  session d'utilisateur, avec l'intention durable déjà en place ;
- le bloc unique « Position et antenne » du point 9 : la ligne d'état, la source de la position,
  « Annuler » (qui appelle le hub), l'historique ;
- le retrait de ce qui fait double emploi : « origine à préciser », le bouton « Reprendre la
  position calculée par le hub » qui ne déclare rien ;
- le « Contrôle de position » local (`pilier`) reste : il marche sans hub et ne corrige rien.

## 13. Ce qui n'est pas prouvé

- **Les seuils ne sont pas validés sur les séries réelles du hub.** Ils viennent de bancs
  (§ 1.7), pas de `base_network_history` en service. Avant d'allumer la fonction sur de vraies
  bases, il faut une épreuve selon `AGENTS.md` § 4 ter : protocole commité d'abord, jours de
  réglage, jours d'épreuve jamais vus, fausses corrections comptées par épisode. La fonction peut
  tourner d'abord « à blanc » : elle décide et journalise, sans rien publier.
- La hauteur est la composante la moins sûre (troposphère, antennes non calibrées : « écart
  vertical de quelques centimètres possible » dit déjà le hub quand une antenne n'est pas
  modélisée). Le seuil de 3 cm en hauteur est le plus fragile.
- Neige ou givre sur une antenne déplacent la position apparente de quelques centimètres pendant
  des jours, puis tout revient. La fenêtre de 24 heures ne l'exclut pas ; le cas « retour » et
  l'annulation le rattrapent, pas plus.
- Les époques des positions déclarées ne sont pas connues du hub (§ 3.2).
- Rien n'a été essayé sur du vrai matériel.

## 14. Questions pour le propriétaire

Chaque question a une proposition par défaut ; c'est elle qui est codée tant que vous n'avez pas
tranché.

| # | Question | Proposition par défaut |
|---|---|---|
| 1 | Seuil de correction : à partir de quel écart stable corriger ? | 2 cm en plan, 3 cm en hauteur ; le saut reste défini à 3 cm |
| 2 | Combien de temps la nouvelle position doit-elle tenir ? | 24 h après un saut, 48 h pour un écart de départ, 72 h après une dérive (l'ancienne règle disait 6 h) |
| 3 | Plafond de correction automatique | 30 cm ; 2 m pour un écart de départ en mise en service |
| 4 | Base sans voisines : corriger d'après le PPP seul ? | Non. À revoir quand Ginan donnera des positions éprouvées |
| 5 | Rovers connectés en permanence (robots) : forcer la correction après un délai ? | Non : attendre, prévenir après 24 h, laisser une personne choisir le moment |
| 6 | Dérive en cours : suivre le mouvement par des corrections successives ? | Non : prévenir tout de suite, corriger une fois le mouvement arrêté |
| 7 | Accord de la Station : coché d'office à l'appairage ? | Non coché d'office ; à cocher par le propriétaire de chaque Station. Pour vos propres Stations, une seule case suffit |
| 8 | Après une annulation | Corrections automatiques suspendues pour cette base jusqu'à reprise par une personne |
| 9 | L'ancienne correction (`auto_correct`, 6 h) | Laissée en place et inactive quand la nouvelle est allumée ; à retirer dans une PR à part, avec votre accord |
| 10 | Contrats 8, 9 et 11 : ils disent « le hub n'applique jamais » | À amender dans la PR 3 selon le § 7 : le hub publie, la Station applique si son propriétaire l'a permis ; toujours aucune coordonnée, aucune commande |
| 11 | Épreuve sur données réelles avant d'allumer | Oui, selon § 4 ter, sur les séries du réseau ; en attendant, marche « à blanc » possible |
| 12 | Ginan ou PRIDE PPP-AR comme second contrôle | Plus tard, dans une PR à part, après la même épreuve |
