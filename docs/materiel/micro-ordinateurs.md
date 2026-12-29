# Micro-ordinateurs recommandés pour une base RTK (4 novembre 2026)

> **Le hub ne va pas sur un Raspberry Pi** : il s'installe sur un serveur ou un PC. Configuration conseillée :
> [README, configuration de la machine](../../README.md#configuration-de-la-machine).

> **Mise à jour du 6/11 : tout le calcul est centralisé sur le hub.** Décision du propriétaire
> (« centralise tout dans le hub et dimensionner le VPS ») : le SSR régional (Ginan), le PPP et
> le contrôle des bases tournent sur le serveur du hub, un VPS x86 qui sert toute la région.
> Plus de carte de 16 Go dans les bases, plus de machine Ginan à la maison. **Une base, même
> la base SSR à deux récepteurs, tient sur une carte de 1 à 2 Go** (station mesurée : moins de 5 %
> d'un cœur et 30 à 60 Mo par récepteur) : la station écrit ses RINEX au fil de l'eau sur disque
> depuis le 6/11, sa mémoire ne dépend plus de la durée des fichiers. Les lignes « Fournisseur SSR
> régional » et « Caster + hub » ci-dessous sont remplacées par
> [`../deploiement-vps.md`](../deploiement-vps.md).

Demande du propriétaire (4/11, 9 h 08) : une recommandation **minimum** et **recommandée** pour
le micro-ordinateur d'une base RTK/SSR, et de même pour le caster. Les chiffres de charge viennent
de nos mesures (`docs/moteur.md`, essais e2e) ; les prix sont des ordres de grandeur TTC en France
fin 2026, à vérifier au moment de l'achat.

## 0. En bref

| Rôle | Minimum | Recommandé |
| --- | --- | --- |
| **Base RTK** (Station de RTK Community, édition conviviale : un ou plusieurs récepteurs, un à trois casters par récepteur) | Raspberry Pi Zero 2 W (512 Mo) ou Pi 3B+, carte microSD industrielle | **Raspberry Pi 4 (2 Go)** ou Pi 5 (4 Go), **Ethernet**, alimentation 5 V officielle, carte microSD industrielle ou SSD USB |
| **Base RTK Master** (entrées de secours, serveur TCP, fichiers RTCM, console complète) | Raspberry Pi 4 (4 Go), SSD USB | **Raspberry Pi 5 (8 Go) + NVMe** (HAT M.2), ventilateur actif, RTC avec pile, onduleur ou batterie |
| **Fournisseur SSR régional** (Ginan, cloisonné) | ~~Raspberry Pi 5 (16 Go)~~ : remplacé le 6/11 | **Serveur du hub** (VPS x86), dans son conteneur : [`../deploiement-vps.md`](../deploiement-vps.md) |
| **Caster + hub** | un serveur ou un PC, jusqu'à 100 bases : 4 cœurs, 8 Go, SSD de 250 Go | pour 1 000 bases (objectif) : 8 cœurs, 32 Go, SSD NVMe de 500 Go |

Règles communes : **Ethernet** plutôt que Wi-Fi pour tout ce qui sert des flux ; **jamais une
microSD grand public** pour un service qui écrit en continu (PostgreSQL, archives, RINEX) ; une
**horloge temps réel** (RTC) ou un accès NTP garanti ; une alimentation officielle (le Pi 5 bride
l'USB sous 5 A) ; le **cloisonnement** : une machine par rôle critique (base, hub/caster, SSR).

## 1. Base RTK : Station de RTK Community

### Ce que la station demande

Le logiciel est un binaire Rust statique, sans base de données : lecture d'un ou plusieurs
récepteurs (série/USB, TCP), tramage RTCM, réécriture 1005/1033, injection, bascule, sources
NTRIP vers un à trois casters, API locale et interface web légère. Mesuré en essai local : **moins
de 5 % d'un cœur** et **30 à 60 Mo** de mémoire pour une chaîne à 1 Hz MSM7 (édition Station) ;
l'édition Master avec deux récepteurs, serveur TCP, fichiers RTCM horaires et liaison au hub reste
sous 10 % d'un cœur de Pi 4. Le réseau sortant est de 1 à 5 ko/s par caster.

Ce qui compte vraiment pour une base : **la continuité** (alimentation, redémarrage propre,
reprise de la liaison), **l'horloge** (datation de la télémétrie et des fichiers) et **le port du
récepteur** (USB natif du F9P, convertisseur USB-série fiable).

### Minimum

- **Raspberry Pi Zero 2 W** (quadricœur A53 à 1 GHz, 512 Mo) ou **Pi 3B+** : suffisant pour
  l'édition conviviale, un récepteur en USB, un à trois casters. Wi-Fi seulement sur le Zero 2 W :
  acceptable pour une base à l'intérieur, pas pour un site isolé ; un adaptateur USB-Ethernet
  règle le point.
- Carte microSD **industrielle** (endurance « high endurance », 32 Go) ; sans écriture continue,
  elle tient des années. Prix du lot : 30 à 50 €.
- Alternatives équivalentes : Orange Pi Zero 3 (1–4 Go, Ethernet), Radxa Zero 3W ; l'image
  Docker arm64 de la station et les binaires statiques aarch64/armv7 y tournent.

### Recommandé

- **Raspberry Pi 4 (2 Go)**, ou **Pi 5 (4 Go)** si l'on veut une marge pour le Master plus tard :
  Ethernet Gigabit, USB 3, alimentation officielle 15 W (Pi 4) ou 27 W (Pi 5).
- **Stockage** : microSD industrielle pour l'édition conviviale ; **SSD USB** (ou NVMe sur Pi 5)
  dès que l'on enregistre (RINEX, fichiers RTCM horaires du Master : ≈ 1 Go par mois à 1 Hz).
- **RTC** avec pile (HAT ou module I²C ; le Pi 5 a un connecteur RTC natif) : datation correcte
  avant la première synchronisation réseau.
- **Alimentation secourue** : petit onduleur ou batterie 5 V « pass-through » (UPS HAT) ; la base
  doit survivre aux microcoupures, le récepteur aussi (alimenté par le Pi en USB).
- **Boîtier** : passif aéré suffit pour un Pi 4 ; ventilateur actif pour un Pi 5 (le processeur
  bride au-delà de 80 °C). Site extérieur : boîtier IP65 avec le récepteur, câble d'antenne court.
- Prix du lot : 90 à 150 € (Pi 4 2 Go), 120 à 180 € (Pi 5 4 Go + NVMe).

### Master (plusieurs récepteurs sur une même antenne, secours, RINEX)

- **Pi 5 (8 Go) + NVMe** : chaque chaîne supplémentaire coûte quelques pour cent de cœur ; le
  stockage et la mémoire comptent pour les fichiers et le contrôle croisé. Un Pi 4 (4 Go) avec SSD
  USB reste suffisant pour deux ou trois récepteurs.
- Deux prises réseau utiles (USB-Ethernet en secours, ou 4G de secours) pour une base de réseau.

## 2. Fournisseur SSR régional (Ginan), cloisonné

Résumé (la note détaillée n'est pas dans ce dépôt ; construction de l'image : `deploy/ginan/README.md`) :

- **Jamais sur le même Pi que le hub ou la base** : le mode réseau de Ginan occupe durablement
  2 à 4 cœurs et plusieurs gigaoctets ; le hub et la base doivent rester réactifs.
- **Minimum** (banc différé, réseau de ≤ 10 stations) : Raspberry Pi 5 **16 Go** + NVMe,
  ventilateur actif. Prix ≈ 150 à 200 €.
- **Recommandé** (mode réseau temps réel, 15 à 30 stations) : **Orange Pi 5 Plus 16 ou 32 Go**
  (RK3588 : 4 × A76 à 2,4 GHz + 4 × A55, NVMe, deux ports 2,5 GbE pour un VLAN dédié) ; sinon
  Orange Pi 5 Max/Ultra 16 Go. Prix ≈ 150 à 250 €. Sous Armbian Debian 12 arm64 (noyau
  Rockchip, moins « upstream » que le Pi : prévoir une mise à jour prudente).
- **Alternative sans construction** : mini-PC x86 (Intel N100 ou N305, 16–32 Go, NVMe,
  ≈ 200–300 €) : binaires et image Docker officiels de Ginan, consommation 10 à 15 W.
- **Module IA (NPU)** : inutile pour Ginan (calcul en double précision sur CPU).

## 3. Caster et hub : Hub de RTK Community

### Ce que le hub demande

Le caster (C, libevent) coûte presque rien : quelques milliers de clients tiennent sur un cœur.
Ce qui pèse, c'est le **hub** : PostgreSQL (séries QC, sessions, télémétrie, journaux), `gnss-qc`
(décodage MSM de chaque base, ciel, QC par signal, archive), `gnss-ppp live` (PPP par base suivie
≈ 1 époque/s, ligne de base RTK par liaison, ajustement réseau, couplage), `gnss-ssr`
(combinaison), `vbsd` (bases virtuelles), les sauvegardes. Mesures : une ligne de base RTK coûte
≈ 1,1 ms par époque sur x86 en version optimisée ; un PPP-AR de
base 2 à 3 ms. Un réseau de **50 bases** suivies (PPP + deux liaisons RTK chacune) occupe donc
moins d'un cœur x86 pour le moteur, PostgreSQL et le QC, plus les pics
(sauvegardes, ajustement réseau, « Demander à l’assistant IA » ne coûte rien localement).

Mémoire : hub + PostgreSQL + QC ≈ 1,5 à 2,5 Go pour 50 bases ; l'archive RTCM (option) ≈ 1 Go par
base et par mois ; la base de données ≈ 18 Mo par base et par jour (mesuré le 6 décembre 2026,
[capacité](../exploitation/capacite.md)), gardés 30 jours d'origine.

### Quelle machine

- **Un serveur ou un PC x86** : [README, configuration de la machine](../../README.md#configuration-de-la-machine).
  Le hub n'a pas besoin de GPU.
- **Deux machines** : caster + hub d'un côté, Ginan de l'autre (§ 2) ; la base de référence du
  propriétaire sur son propre Pi. Pas de rôle partagé.

## 4. Ce qu'il ne faut pas faire

- Faire tourner la base RTK **et** le hub sur la même machine : une mise à jour du hub coupe la
  base ; une base ne doit dépendre que de son récepteur, de son alimentation et de son réseau.
- Microcarte grand public pour PostgreSQL ou l'archive : elle meurt en quelques mois.
- Pi 5 alimenté par un chargeur de téléphone : l'USB (récepteur, SSD) est bridé à 600 mA.
- Wi-Fi pour une base de réseau ou pour le hub : coupures et latence imprévisibles.
- Un seul point d'alimentation sans secours pour le hub : tout le réseau le sent.

## 5. Liste d'achat type

- **Base conviviale** : Pi 4 2 Go, alimentation officielle, microSD industrielle 32 Go, boîtier
  aéré, câble Ethernet ; récepteur ZED-F9P ou UM982 en USB. ≈ 110 € hors récepteur.
- **Base Master** : Pi 5 8 Go, HAT NVMe + SSD 256 Go, ventilateur actif, alimentation 27 W, pile
  RTC, UPS HAT ou petit onduleur. ≈ 220 € hors récepteurs.
- **SSR régional** : Orange Pi 5 Plus 16 Go, SSD NVMe 256 Go, alimentation 5 V 4 A, boîtier
  ventilé. ≈ 220 €. Ou mini-PC N100 16 Go ≈ 250 €.
