# Audit : plusieurs récepteurs sur une base RTK, et la base expérimentale SSR (6/11/2026)

Demandes du propriétaire (6/11) :

- 8 h 12 : « les trois [secours double/triple, mixte caster ↔ récepteur, fusion sur une même
  antenne], la correction du flux s'il manque des constellations pour ne faire qu'un seul flux en
  temps réel, utiliser un deuxième récepteur pour le RINEX ; fais un audit à quoi peut servir
  plusieurs récepteurs dans une base RTK » ;
- 8 h 34 : « l'autre jour on parlait de base expérimentale régionale SSR, c'est déjà oublié
  visiblement ».

La première version de cet audit (8 h 20) ne reprenait pas la base expérimentale SSR. Elle est
pourtant conçue autour de plusieurs récepteurs. Cette version la réintègre, avec les travaux qui
en parlent : `docs/base-ssr/` (base, boîtier 1 à 4 récepteurs, réseau expérimental),
`docs/feuille-de-route-precision.md` (§5 réseau régional, §6 séparateur, §6 bis récepteurs) et
`docs/ginan-ppp-ssr-regional.md` (plan PPP-SSR régional avec Ginan).

## 1. Les usages

| # | Usage | Montage | Intérêt | Où c'est prévu | Station de RTK Community |
|---|---|---|---|---|---|
| 1 | **Secours** (double, triple) : un récepteur de secours prend le relais | même antenne (séparateur) ou antennes voisines | continuité : panne de récepteur, de câble, mise à jour, redémarrage. Un réseau SSR supporte mal les trous et les réinitialisations | base-ssr §6 (« si une chaîne tombe, l'autre garde la base ») | entrées de secours d'une chaîne (Master) ; **lot du 6/11 : secours par une autre chaîne** |
| 2 | **Mixte** : chaque caster choisit son récepteur | quelconque | UM982 pour Centipède et le VBS, mosaic-X5 pour le hub, Ginan et le RINEX, un autre pour Onocoy | feuille §6 bis, base-ssr §3.1 | une chaîne par récepteur ; **lot du 6/11 : déplacer un caster d'un récepteur à l'autre, tableau « qui alimente quoi »** |
| 3 | **Un récepteur, deux présentations** : antenne réelle pour le hub, `ADVNULLANTENNA` pour Centipède | une antenne | position absolue au hub (PCO et PCV ANTEX), convention Centipède préservée | base-ssr §1, réseau expérimental §1 | fait (`antenna = "null"` par caster) ; **lot du 6/11 : réglable depuis la page** |
| 4 | **Complément de constellations** : un seul flux qui réunit ce que chaque récepteur sait faire | **même antenne** obligatoire | un récepteur sans GLONASS ou sans BeiDou B3 complété par un autre | feuille §6.2 (« à n'activer que sur un point de montage expérimental ») | **lot du 6/11 : complément en temps réel**, époque par époque (§4) |
| 5 | **RINEX par un second récepteur** | même antenne ou non | levé de 24 h, enregistrement long à 1 s sur le récepteur géodésique, sans charger celui qui diffuse | base-ssr §4.2 à 4.4 (levé absolu), Ginan étape 1 | RINEX sur n'importe quelle chaîne ; **lot du 6/11 : un enregistrement se déplace comme un caster** |
| 6 | **Contrôle croisé** (ligne de base nulle) | même antenne | les doubles différences valent zéro au bruit près ; tout écart désigne un récepteur, le séparateur ou un câble | feuille §6.1 | fait : `crosscheck` (satellites, C/N0 par bande), agents (antenne commune, câble d'un récepteur) |
| 7 | **Biais de code par unité** (UM980, L2 P(Y)) | même antenne qu'un récepteur de référence | le biais C2W propre à chaque UM980 (jusqu'à 3,24 m d'étalement sur la flotte) se mesure contre un mosaic sur la même antenne ; utile au VBS et à l'estimation des biais d'un réseau SSR | feuille §6 bis | à faire : mesure par ligne de base nulle sur le hub |
| 8 | **Récepteur virtuel** : par satellite, le signal le plus propre des deux récepteurs | même antenne | horloge et biais entre récepteurs estimés sur la ligne de base nulle, puis retirés | feuille §6.3 (« l'idée la plus neuve, la plus délicate ») | à faire (Opus max ou Fable) |
| 9 | **Site à deux antennes** : ligne de base courte permanente (1 à 5 m) | deux antennes, deux récepteurs simples | un support qui bouge d'un millimètre se voit ; calibration relative de terrain (PCO vertical L5/E5/E6) ; multitrajet du site séparé de celui de l'antenne | base-ssr réseau §6, feuille §6.4 | à faire : RTK entre deux chaînes (moteur `baseline` du hub réutilisable) |
| 10 | **Mise à jour sans coupure** | même antenne | le firmware d'un récepteur se met à jour pendant que l'autre diffuse | — | maintenance par chaîne + secours (1) |
| 11 | **Second avis** (comparaison de modèles) | même antenne | un X20P à côté d'un UM980 ou d'un mosaic : défauts d'un modèle, d'un firmware | base-ssr §3.1 (X20P « second avis ») | contrôle croisé (6) ; RINEX des deux chaînes |
| 12 | **Temps et fréquence** (PPS, NTP) | — | horloge du site | — | hors de portée de la station (chrony + PPS) |

## 2. La base expérimentale SSR : ce qu'elle prévoit

Rappel des choix faits du 3 au 5/11 (`docs/base-ssr/`) :

- **Une base, deux usages** : flux vers Centipède en `ADVNULLANTENNA`, flux et RINEX vers le hub
  avec l'antenne réelle calibrée (VSP6037L `TWIVSP6037L NONE`, ou ANT3B `AS-ANT3BCAL01 NONE`
  calibrée NGS sur G01 et G02 seulement).
- **Boîtier de 1 à 4 récepteurs** sur un Pi 5, alimentation secourue sur rail DIN (≈ 10 à 15 W
  pour 2 à 4 récepteurs).
- **Séparateur** : passif 2 voies (≈ 3,5 dB) ou ArduSimple 1→4 (≈ 7 dB, L5 compris) ; **seule la
  sortie RF1 alimente l'antenne** : le récepteur branché sur RF1 doit rester en marche, sinon tous
  perdent le signal. TW164 ou TW165 (« Smart Power », n'importe quel récepteur alimente
  l'antenne) pour 3 ou 4 récepteurs.
- **Récepteurs par rôle** : UM982 pour une base qui sert au VBS (pas de P(Y)) ; mosaic-X5 en
  référence (SBF, RINEX, portée VBS 30 à 60 km) ; UM980 complet mais avec le biais L2 P(Y) par
  unité, que les firmwares 20739 et 25621 ne corrigent pas ; X20P en second avis seulement ; F9P
  correct en RTK direct, inutilisable pour le VBS.
- **Site de référence à deux antennes** sur un ou deux sites : ligne de base courte, calibration
  relative, multitrajet, secours.

Conséquences pour la station :

1. **Le récepteur sur RF1** est un point unique de défaillance. Si l'on débranche ce récepteur, la
   chaîne qui le lit passe en « débranché » sans défaut (plug and play du 6/11), mais **les autres
   récepteurs du groupe d'antenne perdent alors leur signal**. L'agent Signal le classe déjà en
   « antenne commune » (tous les récepteurs d'un groupe à la fois). À ajouter : marquer dans
   Réglages le récepteur qui alimente l'antenne, pour que l'agent nomme la cause directement.
2. **Le choix du récepteur par caster** (usage 2) est le cœur de cette base : le mosaic alimente
   le hub et le réseau SSR, l'UM982 alimente Centipède.
3. **Le levé absolu de 24 h** (base-ssr §4.4) se fait sur le récepteur de référence, en RINEX 1 s,
   pendant que l'autre récepteur diffuse (usage 5).

## 3. Le réseau régional SSR : où en est le plan

Plan du 4/11 (`docs/ginan-ppp-ssr-regional.md` §4) :

| Étape | Contenu | État |
|---|---|---|
| 0 | Hub en « PPP-RTK léger » : SSR globales combinées (IGS, CNES…) + atmosphère régionale `atmo` (STEC des bases fixées, VTEC IGS 201, ZWD) | en place côté hub ; un fournisseur SSR réel reste à brancher par l'exploitant |
| 1 | **Banc Ginan en différé** : RINEX archivés par le hub passés dans Ginan 4.1.4 (Docker, sur un PC, jamais sur le serveur d'essai), comparés au PPP du hub et au levé | non fait (1 à 2 jours) |
| 2 | **Ginan en mode réseau** sur le **serveur du hub** (VPS x86, décision du 6/11 : tout centralisé, rien de lourd dans les bases ; [`../deploiement-vps.md`](../deploiement-vps.md)), dans son conteneur et cloisonné, nos bases + 5 à 10 stations RGP/EUREF : horloges, biais de code et de **phase**, ZTD, STEC, publiés en SSR sur notre caster comme une source de plus | non fait (1 à 2 semaines) ; prise en charge arm64 proposée à Ginan (PR n° 207), moins utile désormais |
| 3 | Ce que le hub garde en propre : contrôle des bases, combinaison, atmosphère, caster | en place |

Réserve écrite le 3/11 (feuille §5) : « à ne pas rouvrir pour l'instant ». Les essais du VBS
Centipède n'ont montré aucun gain pour les rovers RTKLIB en doubles différences. La cible reste
**la convergence du PPP du hub** (levés, surveillance des bases) et le PPP-RTK des rovers natifs.
La décision de rouvrir appartient au propriétaire.

**Ce que plusieurs récepteurs apportent au réseau régional** :

- **Un flux propre par base vers Ginan** : le récepteur de référence (mosaic) alimente le hub et
  Ginan, sans que le choix de Centipède en dépende (usage 2).
- **Des biais de code connus** : une paire UM980 + mosaic sur une même antenne mesure le biais
  C2W de chaque UM980 (usage 7). Sans cette mesure, ces UM980 sont à écarter de l'estimation des
  biais de code du réseau, car leur biais propre fausserait ceux des satellites.
- **La continuité** : le secours évite les trous et les réinitialisations du filtre réseau
  (usage 1).
- **L'absolu des stations du réseau** : levé de 24 h sur le récepteur de référence (usage 5).
- **Le contrôle de déplacement** des sites à deux antennes (usage 9) : une station qui bouge
  fausserait l'atmosphère et les biais du réseau.

## 4. Le lot du 6/11 (envoyé ce soir)

État à 9 h : code écrit et essais unitaires verts pour le secours par une autre chaîne et le
complément. Le reste suit dans la journée. Tout est vérifié de bout en bout avant l'envoi.

- **Secours par une autre chaîne** (`kind = "chain"`, Master) : le récepteur B garde sa chaîne et
  ses casters, et sert de secours au récepteur A. Bascule et retour selon les règles existantes
  (`failover_after_s`, fin d'époque, identifiant de station décalé du rang de secours, pour que
  les rovers sachent qu'ils ont changé de récepteur). B sur une autre antenne : la 1005 et la
  1033 sont celles de B (sa chaîne), jamais la position de A. Pas de chaîne qui se secourt
  elle-même ni de secours en cascade.
- **Complément de constellations** (`[pipeline.complete] from = ["B"]`, Master, même groupe
  d'antenne exigé) : une constellation absente du récepteur de la chaîne depuis 5 s est prise chez
  B, à la même époque (temps GPS ; GLONASS et BeiDou ramenés au temps GPS). Les MSM pris portent
  l'identifiant de station de la chaîne et le drapeau « autre message à suivre ». La trame qui clôt
  l'époque reste la dernière ; elle attend B au plus 300 ms. Un MSM en retard est écarté. Les
  éphémérides de la constellation manquante passent aussi. Le complément cesse dès que le
  récepteur principal la fournit de nouveau.
  **Point de montage expérimental conseillé** (feuille §6.2) : une chaîne « exp » dont l'entrée
  est la chaîne A, complétée par B, avec son propre caster. Les casters de A restent intacts.
- **Mixte** : déplacer une sortie (caster, caster local, serveur TCP, série, enregistrement) d'un
  récepteur à l'autre ; tableau « qui alimente quoi ».
- **RINEX par le second récepteur** : enregistrement ajouté ou déplacé sur la chaîne B.
- **Antenne** depuis la page (Station et Master) : type IGS et radôme, numéro de série, hauteur,
  groupe d'antenne, décalage du centre de phase L1 (nécessaire pour `ADVNULLANTENNA`), et
  présentation par caster (antenne réelle ou `ADVNULLANTENNA`).
- **Onglet Flux** : débit de chaque type RTCM, satellites par constellation, C/N0 par bande,
  latence, débit reçu (1 h, 6 h, 24 h), C/N0 selon l'élévation, entrées (secours compris),
  sorties, messages ; état du complément (constellations prises, MSM ajoutés).

## 5. Limites à connaître

- **Complément** : les deux récepteurs doivent partager l'antenne, sinon le flux mélangerait deux
  positions. Les horloges des deux récepteurs diffèrent. Comme une constellation vient tout
  entière d'un même récepteur, les doubles différences d'un rover restent cohérentes. En revanche,
  un rover qui fait des différences **entre** constellations, ou qui estime un biais entre
  constellations, voit ce biais changer quand le complément commence ou cesse. D'où le point de
  montage expérimental. La 1033 et la 1230 restent celles du récepteur principal : si GLONASS
  vient du second récepteur, ses biais ne sont pas annoncés.
- **Secours sur une autre antenne** : les rovers voient la position de la base changer avec
  l'identifiant décalé, et réinitialisent leur solution. C'est voulu.
- **Séparateur passif à RF1** : voir §2, conséquence 1.
- Non faits : usages 7, 8, 9 et 12, banc Ginan (étape 1).

## 6. Suite proposée, dans l'ordre

1. Marquer le récepteur qui alimente l'antenne (§2, conséquence 1) : petit, utile tout de suite.
2. Ligne de base nulle et courte entre deux chaînes, calculée par le hub (usages 6, 7 et 9) :
   écart en millimètres, alerte de déplacement, biais C2W par UM980.
3. Banc Ginan en différé (étape 1) sur les RINEX du levé : qualification indépendante du PPP.
4. Récepteur virtuel (usage 8), puis Ginan en mode réseau (étape 2), si le propriétaire décide de
   rouvrir le réseau régional.
