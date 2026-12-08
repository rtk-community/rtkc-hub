# Ginan 4.1.4 face à MRTKLIB / RTKLIB-explorer, et plan d'un PPP-SSR régional (4 novembre 2026)

Demande du propriétaire (4/11, 7 h 02) : « regarde si Ginan 4.1.4 apporte quelque chose, en plus
de MRTKLIB / RTKLIB EX, notamment dans l'élaboration d'un plan de base PPP-SSR régional ». Lecture
des sources publiques le 4/11 (dépôt GitHub de Geoscience Australia, CHANGELOG, documentation,
articles) ; rien n'a été installé ni exécuté.

## 1. Ce qu'est Ginan, et ce que 4.1.4 change

Ginan est la boîte à outils d'analyse GNSS de Geoscience Australia (programme Positioning
Australia), libre, en C++ : un **PEA** (Parameter Estimation Algorithm, filtre de Kalman unifié
« utilisateur » et « réseau », avec lissage RTS), un **POD** (détermination d'orbites précises),
des scripts d'analyse et de tracé, une interface graphique depuis la version 4. Il lit RINEX, RTCM 3
(flux NTRIP) et, depuis 4.1, SBF ; il écrit SP3, CLK, SINEX, Bias-SINEX, TRO, et des **flux RTCM
SSR** vers un caster (orbites et horloges 1057–1068 / 1240–1270, biais de code et de phase, VTEC
1264, IGS SSR 4076). Geoscience Australia l'exploite en continu pour diffuser ses propres
corrections (flux `SSRA00GAA0`).

Ce que les versions 4.x apportent (CHANGELOG) :

- **4.0 (12/2025)** : réécriture du cœur sur OpenBLAS/LAPACK (jusqu'à 30 % plus rapide en mode
  réseau), modes utilisateur et réseau unifiés (un seul modèle d'observation), meilleur filtrage des
  aberrants avant et après ajustement (test ω), remise à zéro périodique du filtre, estimation de
  modèles **sur grille**, modèle box-wing, biais de code GLONASS dépendants de la fréquence,
  taux de biais lus dans les fichiers BIA/BSX.
- **4.1 (01/2026)** : modes SBAS/SouthPAN (L1, DFMC, PPP via SouthPAN), entrée SBF (Septentrio),
  correction de l'**envoi SSR** (codes de messages RTCM mal affectés), biais de code forcés à zéro
  quand l'état est entièrement contraint.
- **4.1.2 (06/2026)** : métadonnées de récepteur dans l'extension RTCM, rechargement de la
  configuration qui retire les flux supprimés, diagnostics de resynchronisation, chargement
  océanique et atmosphérique dans l'interface.
- **4.1.3 (08/2026)** : choix de l'IODE le plus récent pour les éphémérides en temps réel, garde
  de 30 s avant de changer d'IODE dans un flux SSR envoyé (exactement le problème que notre
  `combine` traite par « jeu IOD SSR » depuis le 3/11).
- **4.1.4 (16/09/2026)** : option PPP qui estime les **résidus troposphériques par un processus de
  Gauss-Markov** (en plus de la marche aléatoire), correctifs SouthPAN L1 et DFMC. C'est un
  correctif mineur ; rien de nouveau pour un service de corrections.

## 2. Ce que Ginan fait que ni MRTKLIB ni RTKLIB-explorer ne font

| Besoin | RTKLIB-explorer (demo5) | MRTKLIB (fork d’un agent) | Ginan 4.1.4 | Notre moteur (`gnss-engine`) |
| --- | --- | --- | --- | --- |
| RTK rover / base (OSR) | oui, référence du terrain | oui + LAMBDA externe (banc) | non (ce n'est pas son objet) | `baseline` (base à base, contrôle) ; le rover reste RTKLIB |
| PPP utilisateur avec SSR | oui (PPP, PPP-AR limité) | idem | oui, non combiné multi-fréquence, AR, RTS | oui, non combiné, AR, contrôle des bases |
| **Produire** des horloges satellites | non | non | **oui** (mode réseau, temps réel ou différé) | non (nous **combinons** des fournisseurs) |
| Produire des biais de code et de **phase** | non | non | **oui** (1059/1243, 1265/1267, Bias-SINEX) | non |
| Orbites précises | non | non | oui (POD, différé ; en temps réel, orbites prédites) | non |
| ZTD par station, fichier TRO/SINEX | partiel (sortie) | partiel | **oui** | oui (`base_atmo`, pas de SINEX TRO) |
| Ionosphère réseau | non | non | **oui** : STEC par trajet, VTEC harmoniques (1264), grille | oui : champ plan régional par différences entre satellites, VTEC IGS 201 degré 2 |
| Flux SSR RTCM/IGS en sortie | non | non | **oui** | oui (combiné + VTEC) |
| Lissage RTS, réinitialisation, grilles | non | non | oui | non |
| Coût d'exploitation | léger (C) | léger | lourd : C++, Docker, > 8 Go de RAM pour 80–250 stations, produits IGS (orbites, EOP), Mongo facultatif | léger (Rust, Pi) |

Conclusion courte : **Ginan est le seul des trois qui fabrique des corrections SSR** (horloges,
biais, atmosphère) à partir d'un réseau de stations. MRTKLIB et RTKLIB-explorer sont des moteurs de
rover : ils consomment. Notre moteur se place entre les deux : il contrôle les bases (PPP, RTK,
réseau), combine des SSR externes et y ajoute une **couche atmosphérique régionale**, mais il ne
produit ni horloges ni biais satellites.

## 3. Ce qu'un « PPP-SSR régional » demande, et où nous en sommes

Un service PPP-SSR régional (PPP-RTK) diffuse, pour une région de quelques centaines de
kilomètres :

1. **orbites et horloges** satellites (globales : elles ne dépendent pas de la région) ;
2. **biais de code et de phase** satellites, cohérents avec ces horloges (sans eux, pas de
   fixation d'ambiguïtés chez le rover) ;
3. **atmosphère régionale** : VTEC ou STEC par satellite, ZWD, interpolés au rover — c'est elle
   qui fait passer l'initialisation de 10–20 min (PPP-AR) à moins d'une minute.

| Composant | Aujourd'hui dans le hub | Avec Ginan |
| --- | --- | --- |
| 1. Orbites/horloges | combinaison robuste de fournisseurs externes (IGS RTS, CNES…), datums d'horloge alignés | Ginan en mode réseau sur nos bases + quelques stations RGP/EUREF, orbites IGS ultra-rapides prédites : horloges **propres**, cohérentes avec nos biais |
| 2. Biais | ceux des fournisseurs, combinés | **estimés par Ginan** avec les horloges, publiés en 1265/1267 et Bias-SINEX |
| 3. Atmosphère | `atmo` : STEC par satellite tiré des PPP fixés des bases, champ VTEC plan, ZWD interpolé ; publié en VTEC IGS 201 | STEC par trajet et VTEC harmoniques/grille de Ginan ; l'estimation est plus riche (grille, degré élevé), mais nos rovers n'en consomment pas davantage |

Le point qui manque vraiment pour un service régional complet, ce sont **2.** (biais de phase
propres) et la cohérence 1 + 2. Les refaire dans `gnss-engine` est un chantier de recherche (filtre
réseau à horloges et biais satellites, datum, plusieurs mois) ; Ginan le fait déjà, avec dix ans de
validation par l'IGS et un exploitant qui diffuse en production.

## 4. Plan proposé

**Étape 0 — maintenant, sans Ginan.** Le hub reste en « PPP-RTK léger » : SSR globales combinées
(dès qu'un fournisseur réel est branché par l'exploitant) + atmosphère régionale `atmo`. C'est déjà
ce qui accélère la fixation du PPP des bases et de tout client IGS SSR.

**Étape 1 — Ginan comme banc, différé (1 à 2 jours de travail).** Les RINEX que le hub archive
(`archive`, désormais en 3.04 et 4.02) passent dans Ginan en mode utilisateur (Docker
`gnssanalysis/ginan:v4.1.4`, sur un PC, jamais sur le serveur d'essai), avec produits IGS finaux : positions,
ZTD, STEC par trajet. Comparaison avec notre PPP (`gnss-ppp post`), notre `base_atmo` et le levé
STN : c'est la **qualification sur données réelles** que la feuille de route réclame, par un
logiciel indépendant. Sortie : un rapport et, s'il y a des écarts, des corrections du moteur.

**Étape 2 — Ginan en mode réseau, différé puis temps réel (1 à 2 semaines).** Nos bases + 5 à 10
stations RGP/EUREF (géométrie et rattachement), orbites IGS ultra-rapides, Ginan estime horloges,
biais de code et de phase, ZTD et STEC, et **publie un flux SSR** (1057–1068 / 1265, VTEC 1264 ou
IGS SSR 4076) sur notre caster. Côté hub : ce flux devient **une source SSR de plus** dans
`gnss-ssr` (`POST /ssr/sources`, genre `ssr`, avec un poids), la combinaison le mêle ou le préfère,
et notre `atmo` continue de publier la couche régionale (ou la laisse à Ginan si la sienne est
meilleure sur données réelles). Matériel : une machine x86 de 16 Go (pas le Pi), Docker, accès
aux produits IGS. Essais : le PPP de nos bases avec le SSR Ginan contre le SSR IGS (convergence,
taux de fixation) ; un rover RTKLIB-explorer en PPP-AR sur le flux Ginan.

**Étape 3 — ce que nous gardons en propre.** Contrôle des bases (PPP, RTK, réseau, couplage),
combinaison et qualité des flux, atmosphère régionale, caster et rovers : tout ce qui fait la
valeur du hub. Ginan reste un **fournisseur** parmi d'autres, remplaçable ; aucune logique du hub
ne dépend de lui.

## 5. Matériel : cloisonner les deux fonctions (demande du 4/11, 7 h 40)

> **Mise à jour du 6/11 (décision du propriétaire : « centralise tout dans le hub et dimensionner
> le VPS »).** Ni carte de 16 Go dans les bases ni second ordinateur à la maison : Ginan tourne
> sur le **serveur du hub**, un VPS x86, dans son conteneur avec des limites de processeur et de
> mémoire, et ne parle toujours au hub que par NTRIP. Les binaires officiels x86 de Ginan s'y
> installent tels quels. Dimensionnement et déploiement : [`deploiement-vps.md`](deploiement-vps.md).
> Le reste de cette section décrit l'option abandonnée (machine dédiée à la maison).

Le propriétaire veut que Ginan ne cohabite pas avec Station de RTK Community / le hub si le Pi est
trop juste, et propose un second Pi « en tandem », un module IA, ou un Orange Pi. Proposition :

- **Cloisonnement d'abord, matériel ensuite.** Ginan tourne sur **sa propre machine**, dans son
  conteneur, et ne parle au hub que par NTRIP : il *lit* les flux des bases sur le caster et
  *publie* son flux SSR sur le caster, comme n'importe quel fournisseur. Rien du hub ne dépend
  de lui ; s'il tombe, la combinaison SSR repasse sur les autres sources. Réseau : même VLAN que
  le serveur d'essai ou un VLAN dédié avec seulement le port du caster ouvert. Pas d'accès à la base de données
  du hub, pas de partage de disque.
- **Le Pi d'essai reste à la station, au hub et au caster**, qui doivent rester réactifs (latence des
  corrections, surveillance). Ginan en mode réseau à 1 Hz sur 20 stations occupe durablement 2 à
  4 cœurs et plusieurs gigaoctets : incompatible avec un Pi 5 de 8 Go partagé.
- **Module IA (Hailo « AI HAT », NPU) : inutile pour Ginan.** Ginan est de l'algèbre linéaire en
  double précision sur CPU (OpenBLAS) ; un NPU INT8 n'y sert à rien. Un NPU pourra servir plus
  tard aux agents locaux (niveau 1 du plan IA), mais les modèles de langage utiles y tiennent mal :
  pour cela, un mini-PC x86 avec GPU, ou un service distant, vaudra mieux.
- **Second ordinateur pour Ginan, par ordre de préférence** :
  1. **Orange Pi 5 Plus 16 ou 32 Go** (RK3588 : 4 × A76 à 2,4 GHz + 4 × A55, NVMe M.2, deux ports
     2,5 GbE — pratique pour un VLAN dédié) ; le plus de RAM pour le mode réseau. ≈ 150–250 €.
  2. **Orange Pi 5 Max ou 5 Ultra 16 Go** (même SoC, LPDDR5, NVMe, un seul 2,5 GbE, plus compact,
     ≈ 125–200 €).
  3. **Raspberry Pi 5 16 Go** + NVMe : moins de cœurs (4 × A76), mais l'écosystème logiciel le plus
     simple (Pi OS 64 bits = Debian, noyau à jour) ; suffisant pour le banc différé et un réseau
     de 10 stations.
  4. **Mini-PC x86 (N100/N305, 16–32 Go)** si l'on veut les binaires officiels de Ginan sans
     construire : ≈ 200–300 €, consommation un peu supérieure.
  Point d'attention Orange Pi : noyaux fournisseur Rockchip (Armbian / Orange Pi OS), moins
  « upstream » que le Pi ; pour un service sans écran, Armbian Debian 12 arm64 convient et
  l'image Docker arm64 de `deploy/ginan/` y tourne telle quelle.
- **Capacité attendue** (ordre de grandeur, à mesurer) : RK3588 16 Go — mode réseau temps réel
  sur 15 à 30 stations ; Pi 5 16 Go — 10 à 15 ; différé (banc) : sans limite pratique, juste
  plus lent.

## 6. Contribution amont : Ginan sur Linux arm64 (4/11)

Pour que Ginan tourne nativement sur un Pi 5 ou un Orange Pi 5 sans image maison, la prise en
charge de Linux arm64 a été ajoutée à Ginan lui-même (préréglages CMake `linux-arm64-*`, tâches
CI natives `ubuntu-24.04-arm`, README, CHANGELOG ; aucun changement de source, les 466 unités de
compilation passent une vérification syntaxique AArch64). Demande de fusion ouverte par le
propriétaire : <https://github.com/GeoscienceAustralia/ginan/pull/207> (fourche du propriétaire,
branche `linux-arm64`). Marche à suivre et patch : `deploy/ginan/README.md`, `deploy/ginan/upstream/`.

## 6 bis. Côté hub, fait le 7/11 (étape 2)

Le hub écrit la partie « réseau » de la configuration de Ginan (`crates/hub/src/ginan.rs`, service
`gnss-ssr`) : flux du caster, bases données à Ginan avec un identifiant de 4 caractères gardé,
leur antenne réelle et leur ARP en ITRF2020 (référence validée du hub, ramenée du centre de phase
L1 ou du repère au sol), point de montage de publication et compte de la source (mot de passe
généré par le hub, `secret.yaml` en 0600). Le caster accepte la publication NTRIP 2 de Ginan
(essai de bout en bout), la source SSR « ginan » est déclarée désactivée, un garde-fou signale
l'écho des orbites quand Ginan part des orbites combinées et que sa source est dans la
combinaison. Partie fixe et déploiement : `deploy/ginan/` (profil compose `ginan`).

**Constat en lisant les sources de Ginan 4.1.4 : la publication SSR exige MongoDB.** Le filtre
écrit les précurseurs des corrections dans MongoDB, l'émetteur NTRIP les relit ; construit sans
MongoDB, `pea` publie un flux vide. L'image `deploy/ginan/Dockerfile` du 4/11 (Debian, MongoDB
désactivé) ne convenait donc pas à l'étape 2 : elle est passée à Ubuntu 24.04 avec le pilote
mongo-cxx, comme l'image officielle, et le profil compose ajoute un service `ginan-mongo`.

## 7. Réserves

- Ginan est lourd et mouvant (API YAML remaniée à chaque version majeure) : l'exploiter en temps
  réel demande une machine dédiée et une veille ; le mettre sur le Pi est exclu.
- En temps réel, Ginan utilise des orbites **prédites** (IGS ultra-rapides) : la qualité des
  horloges régionales dépend d'elles ; les orbites ne sont corrigées qu'en différé (POD).
- Le gain réel d'un SSR régional pour les rovers Centipède est nul tant que leurs logiciels
  (RTKLIB, GNSS Master) ne consomment pas de phase bias ni de VTEC : la cible est le PPP-RTK
  des rovers natifs (notre application rover, RTKLIB-explorer en PPP-AR) et nos propres bases.
- MRTKLIB n'a rien à apporter ici (son objet est la résolution d'ambiguïtés côté rover) ;
  RTKLIB-explorer reste le consommateur de référence pour les essais.

## Sources (consultées le 4/11/2026)

- Dépôt et versions Ginan : https://github.com/GeoscienceAustralia/ginan — version 4.1.4 du
  16/09/2026 (résidus troposphériques par Gauss-Markov, correctifs SouthPAN) ; CHANGELOG 4.0 → 4.1.3.
- Documentation « Using the toolkit » (modes réseau et utilisateur, sorties SSR, ionosphère) :
  https://geoscienceaustralia.github.io/ginan/resources/Ginan_Using_the_toolkit_20220318.pdf
- Fiche du flux SSR de Geoscience Australia (1059/1060) :
  https://geoscienceaustralia.github.io/ginan/resources/GA-STREAMdatasheet20220615v01.pdf
- Dao et al., *Regional Ionospheric Corrections for High Accuracy GNSS Positioning* (Remote
  Sensing 2022) : STEC par trajet avec Ginan, grilles régionales, > 8 Go pour 80–250 stations.
- Présentation Locate23 (McClusky) : Ginan en continu, flux 1059/1060, feuille de route (Compact
  SSR, PPP-RTK).
- GPS World, « Positioning Australia expands capabilities with Ginan V4 » (interface, robustesse).
