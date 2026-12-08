# Boîtier de la base : micro-ordinateur, récepteurs, alimentation secourue

Ce boîtier reçoit le Raspberry Pi 5 (Station de RTK Community), un à quatre récepteurs, leur hub USB, le
séparateur d'antenne s'il y en a un, et une alimentation protégée qui tient les coupures de courant.
Deux architectures, puis deux tailles de boîtier.

![Plaque de fond, à l'échelle](boitier-plaque.png)

## 1. Bilan de puissance

| Élément | Puissance typique | Remarque |
| --- | --- | --- |
| Raspberry Pi 5 + SSD NVMe + ventilateur | 6 à 10 W | pointes plus hautes au démarrage |
| SSD externe en USB (au lieu du NVMe) | 1 à 2,5 W | jusqu'à ≈ 1 A au démarrage du disque (§10) |
| Orange Pi 5 Pro / 5 Plus (au lieu du Pi 5) | estimation : 1 à 3 W de plus que le Pi 5 | alimentation demandée : 5 V 4 A en USB-C |
| Récepteur UM980 / UM982 / mosaic (chacun) | 0,5 à 1 W | alimenté par l'USB ou en 3,3–5 V |
| Préampli de l'antenne (par le câble) | ≈ 0,15 W | à prévoir sur un seul récepteur ou sur le séparateur |
| Hub USB alimenté | 1 à 2 W | |
| Séparateur actif | ≈ 0,5 W | |
| **Total, 2 à 4 récepteurs** | **≈ 10 à 15 W** | soit ≈ 1 A sous 13,8 V |

Les deux alimentations envisagées couvrent largement ce bilan : l'adaptateur officiel du Pi 5
(27 W, 5,1 V 5 A, USB-C) et la Mean Well **HDR-60-12** (12 V 4,5 A, 54 W).

## 2. Architecture A : onduleur secteur et adaptateurs

```
Secteur ── onduleur (hors boîtier, à l'intérieur du bâtiment)
              └── boîtier : disjoncteur 2 A ─ parafoudre secteur ─┬─ prise DIN ─ adaptateur Pi 5 27 W ── Pi 5
                                                                   └─ HDR-60-12 (12 V) ─────────────── hub USB 12 V ── récepteurs
```

- Simple, tout se trouve dans le commerce ; l'onduleur (type Back-UPS de 400–700 VA) reste à
  l'abri, et alimente aussi la box internet et le commutateur (la base ne sert à rien sans réseau).
- Inconvénients : deux conversions (230 V → batterie → 230 V → 5 V), l'adaptateur USB-C du Pi n'est
  pas prévu pour un rail DIN (prise modulaire de 2,5 modules), et l'onduleur ne prévient pas le Pi
  d'une coupure longue sans câble USB ou logiciel dédié.

## 3. Architecture B (conseillée) : tout sur rail DIN, secours en 12 V continu

```
Secteur ── disjoncteur 2 A ── parafoudre secteur ── DRC-60A (13,8 V, fonction onduleur) ──┬── batterie 12 V 7 Ah AGM
                                                         │ contacts « secteur absent »,     │
                                                         │ « batterie faible » → GPIO du Pi │
                                                         ├── DDR-30G-5 (5,1 V 6 A) ──────── Pi 5 (USB-C ou broches 5 V)
                                                         └── hub USB alimenté 12 V ──────── récepteurs
```

- **Mean Well DRC-60A** : alimentation de sécurité 13,8 V avec chargeur et bascule sur batterie
  (2,8 A pour la charge + 1,5 A pour la batterie), 40 × 90 × 100 mm, contacts d'alarme « batterie
  faible » et « secteur présent » ; ≈ 60 € TTC constaté.
- **Mean Well DDR-30G-5** : convertisseur 9–36 V → 5 V 6 A, réglable de 4,5 à 5,5 V : le régler à
  **5,1–5,2 V** pour le Pi 5 ; 35 × 54,5 × 90 mm ; ≈ 30 € constaté.
- **Parafoudre secteur auto-protégé** : Hager **SPB715D** (type 2, 1P+N, Imax 15 kA, Up 1,5 kV,
  Uc 275 V), avec son dispositif de déconnexion intégré : pas de disjoncteur ni de fusible à lui
  associer, câblage plus court (meilleure protection), voyant de fin de vie. Son **contact de
  signalisation à distance** se relie, comme les alarmes de la DRC-60A, à une broche GPIO du Pi :
  la station peut alors signaler au hub un parafoudre en fin de vie. Il remplace la référence
  SPN715D. Le disjoncteur 2 A de tête reste nécessaire : il protège le circuit de la base, le
  déconnecteur du SPB715D ne protège que le parafoudre.
- La HDR-60-12 n'est alors plus nécessaire (la DRC-60A fournit le 13,8 V du hub) ; elle reste utile
  en architecture A, ou pour un second hub.
- **Autonomie** avec une batterie 12 V 7 Ah AGM (151 × 65 × 94 mm, ≈ 2,3 kg) pour ≈ 12 W :
  environ **5 heures** (décharge limitée à 80 %, rendement de conversion compris). 12 Ah pour une
  nuit de coupure.
- **Arrêt propre** : les contacts d'alarme de la DRC-60A, reliés à deux broches GPIO du Pi par un
  optocoupleur (ou un petit relais), déclenchent l'arrêt du Pi quand la batterie faiblit ; aucune
  carte SD ni SSD corrompu.
- **Pi 5 alimenté hors USB-PD** : il limite alors ses ports USB à 600 mA au total. Sans gêne ici,
  les récepteurs étant alimentés par le hub 12 V ; sinon `usb_max_current_enable=1` dans
  `config.txt`, l'alimentation fournissant bien 5 A.

## 4. Rail DIN ou plaque de fond

Les deux à la fois : **une plaque de fond** (acier galvanisé du boîtier, ou plaque alu ou PVC
expansé de 3 à 5 mm) qui porte **deux rails DIN TS35** :

| Zone | Contenu | Largeur de rail utilisée |
| --- | --- | --- |
| Rail 1, en haut : énergie | disjoncteur (18 mm), parafoudre auto-protégé SPB715D (≈ 36 mm, largeur à vérifier), DRC-60A (40 mm), DDR-30G-5 (35 mm), borniers de distribution 13,8 V / 5 V / 0 V (≈ 40 mm) ; en architecture A : HDR-60-12 (52,5 mm) et prise DIN (45 mm) | ≈ 170 mm (B), ≈ 230 mm (A) |
| Rail 2, au milieu : calcul et réception | Pi 5 dans un boîtier à clip DIN (ou entretoises sur la plaque), hub USB, récepteurs sur supports à clip DIN (imprimables en 3D, comme le support d'antenne), séparateur | ≈ 300 mm |
| Bas | batterie (posée, sanglée, le plus lourd en bas), passages de câbles | — |

Le rail sépare l'énergie (230 V en haut, loin des récepteurs) du signal ; tout se remplace sans
dévisser la plaque.

## 5. Dimensions du boîtier

| Version | Contenu | Plaque de fond | Intérieur minimal | Extérieur typique |
| --- | --- | --- | --- | --- |
| **Compacte** (architecture A, onduleur à l'intérieur du bâtiment) | Pi 5, 1–2 récepteurs, hub, HDR-60-12, prise DIN | ≈ 260 × 210 mm | **300 × 250 × 150 mm** | ≈ 320 × 270 × 170 mm |
| **Complète** (architecture B, batterie incluse) | Pi 5, 2–4 récepteurs, hub, séparateur, DRC-60A, DDR-30G-5, batterie 7 Ah | ≈ 350 × 260 mm | **400 × 300 × 160 mm** | ≈ 430 × 330 × 180 mm |

- **Profondeur** : la DRC-60A fait 100 mm, plus 7,5 à 15 mm de rail et le rayon des câbles : 150 mm
  intérieurs au minimum, **160–180 mm conseillés**.
- Un boîtier de 300 × 200 × 180 mm convient à la version compacte avec un seul récepteur, pas à la
  version complète.
- Batterie séparée possible (petit coffret à part, ou à l'intérieur du bâtiment) : la version
  complète tient alors dans 300 × 250 × 160 mm.

## 6. Le boîtier lui-même

- **Indice** IP66 (pluie battante) ; polyester renforcé fibre de verre ou polycarbonate ; **blanc
  ou gris clair**, à l'ombre ou sous un pare-soleil : au soleil, l'intérieur dépasse 60 °C.
- **Températures** : le Pi 5 ralentit vers 85 °C ; une batterie AGM perd environ la moitié de sa
  durée de vie à chaque 10 °C au-dessus de 25 °C. Au-delà de 45 °C intérieurs en été, mettre la
  batterie (ou tout le boîtier) à l'intérieur du bâtiment, sous le toit.
- **Condensation** : un aérateur à membrane (type Gore, M12) en bas ; pas de ventilateur ni
  d'ouvertures, qui font entrer l'humidité et les insectes.
- **Entrées par le dessous** : presse-étoupes M20/M25 pour le secteur, traversée RJ45 IP67 pour
  l'Ethernet, traversée coaxiale (N ou TNC femelle–femelle) avec le **parafoudre coaxial** à
  passage du continu, relié à la barrette de terre.
- **Terre** : barrette de terre sur la plaque, reliée à la terre du bâtiment par le chemin le plus
  court ; parafoudre secteur et parafoudre coaxial sur la même barrette.
- **Plusieurs récepteurs sur une antenne** : séparateur actif à passage du continu sur une seule
  sortie (un seul récepteur alimente le préampli), les autres sorties à charge de 200 Ω ou bloquées
  en continu ; compter ≈ 4 dB de pertes dans le budget du câble (README §3.2).

## 7. Nomenclature indicative

| Élément | Référence | Prix constaté / estimation |
| --- | --- | --- |
| Alimentation de sécurité 13,8 V | Mean Well DRC-60A | ≈ 60 € TTC |
| Convertisseur 5 V 6 A | Mean Well DDR-30G-5 | ≈ 30–38 € |
| Alimentation 12 V (architecture A) | Mean Well HDR-60-12 | ≈ 25–30 € |
| Batterie | 12 V 7 Ah AGM | estimation 20–30 € |
| Parafoudre secteur auto-protégé | Hager SPB715D (ex-SPN715D) | à vérifier à l'achat |
| Disjoncteur 2 A, borniers, 2 rails TS35 | — | estimation 30–45 € |
| Boîtier IP66 400 × 300 × 160 avec plaque de fond | — | estimation 60–120 € |
| Aérateur à membrane, presse-étoupes, traversée RJ45 IP67 | — | estimation 20–30 € |
| Parafoudre coaxial à passage du continu | — | estimation 25–40 € |
| Optocoupleur ou relais pour l'arrêt propre | — | quelques euros |

Prix « estimation » : non constatés sur une page marchande, à vérifier.

## 8. Intérieur du boîtier : stockage, hub, liaisons, séparateur, câbles et connecteurs

### Micro-ordinateur et stockage

- Raspberry Pi 5 (4 ou 8 Go) avec **SSD NVMe sur carte M.2 (HAT)** : la carte SD s'use avec les
  journaux et les fichiers RTCM. Un SSD de 128 à 256 Go suffit (≈ 1 Go par jour et par récepteur
  enregistré en RTCM brut). Refroidissement actif officiel.
- Démarrage sur le SSD ; carte SD absente ou seulement de secours.

### Hub USB et liaison des récepteurs

- **Hub USB 2.0 alimenté en 12 V**, industriel si possible (bornier à vis, montage DIN). Le débit
  d'un récepteur est faible (quelques ko/s) : l'USB 2.0 suffit ; l'USB 3.0 rayonne autour de
  2,4 GHz et peut gêner, à éviter près des récepteurs.
- Liaison des récepteurs **par USB** (port série virtuel) : la plus simple, un câble par récepteur,
  identifié par son numéro de série (règle udev) pour que `base`, `base2`… ne s'échangent pas au
  redémarrage. La station accepte aussi une liaison **série (UART)** directe sur les broches du Pi,
  ou TCP pour un récepteur réseau (mosaic).
- **Câbles USB courts** (20 à 50 cm), blindés, avec ferrite, connecteurs à verrouillage ou fixés par
  collier ; jamais un câble qui pend sur le connecteur d'une carte.
- Le Pi en architecture B : alimenté par la DDR-30G-5 (5,1 V) sur son USB-C ou ses broches 5 V ; le
  hub par le 13,8 V.

### Séparateur : passif ou actif selon le câble

Le budget du câble (README §3.2) décide :

| Situation | Choix | Pourquoi |
| --- | --- | --- |
| 2 récepteurs | **passif 2 voies** | ≈ 3,5 dB de partage |
| 3–4 récepteurs, pertes câble + connecteurs ≤ ≈ 10 dB | **passif 4 voies** possible | ≈ 7–7,5 dB de partage ; gain net encore ≥ 20 dB avec un préampli de 37–40 dB |
| Pertes du câble plus fortes, ou gain net < 15–20 dB | **actif** (Tallysman TW164/TW165) | le gain compense le partage |
| Tous les cas | **passage du continu sur une seule sortie** | un seul récepteur alimente le préampli ; les autres sorties sont bloquées en continu (ou chargées) |

Règle : **gain net à l'entrée de chaque récepteur** = gain du préampli − pertes (câble, connecteurs,
parafoudre, séparateur passif) + gain d'un séparateur actif, **entre ≈ 15–20 dB et ≈ 40 dB** (plage
exacte sur la fiche du récepteur). Les pertes placées après le préampli ne coûtent presque rien en
C/N0 ; un gain net trop faible, si. Sorties inutilisées d'un séparateur : charge 50 Ω (équilibre et
isolation des sorties).

Exemple réel : antenne ANT3B (≈ 40 dB), **30 m de RTK-400** (≈ 5 dB à 1,5 GHz, ≈ 4,3 dB à L5),
≈ 0,8 dB de connecteurs, **séparateur passif ArduSimple 1→4** (≈ 7–7,5 dB) : ≈ 13–14 dB de pertes,
**≈ 26–27 dB de gain net** par récepteur : dans la plage, sans séparateur actif nécessaire.
Vérification : comparer le C/N0 d'un récepteur branché un moment en direct (sans séparateur) avec
celui obtenu à travers le séparateur ; un écart de plus de 1 à 2 dB-Hz signale un problème.

Trois modèles comparés (fiches des fabricants et distributeurs) :

| | ArduSimple passif 1→2 (et 1→4, `AS-ACC-RFSPLIT-L1256-4SMA-00`, 132 € sur la boutique ArduSimple) | Tallysman TW164 (B) | Tallysman TW165 (B) |
| --- | --- | --- | --- |
| Type, voies | passif, 1 → 2 ou 1 → 4 | actif, 1 → 4 | actif, 1 → 4 |
| Bande | 1→4 : **1,1–1,7 GHz, L5/E5a compris** ; 1→2 : 1,2–1,7 GHz selon sa fiche (L5 à confirmer) | 1,1–1,7 GHz, toutes bandes GNSS + bande L | idem |
| Gain / perte | 1→2 : −3,5 dB au plus (≤ 0,5 dB de perte de C/N0) ; 1→4 : la page reprend « 3,5 dB », impossible pour un partage en quatre (6 dB au minimum) : compter **≈ 7 dB** | ≈ 0 dB (compense le partage), facteur de bruit ≈ 3,6–4 dB | **+10 dB**, facteur de bruit ≈ 1,7–2 dB |
| Isolation entre sorties | 20 dB | **≈ 42 dB** | ≈ 22 dB |
| Alimentation de l'antenne | par RF1 seulement (toujours branché) ; RF2 sans continu | « Smart Power » : alimenté par **n'importe quel** récepteur (3,3–12,5 V), bascule si l'un s'arrête ; ≤ 230 mA vers l'antenne ; signale une antenne en défaut | idem |
| Connecteurs | SMA (jarretières SMA–SMA de 15 cm fournies) | TNC ou N ; **SMA aussi en version B** | idem |
| Boîtier | à l'intérieur | aluminium IP67, ≈ 117 × 112 × 38 mm | idem |
| Prix | non affiché | à demander | à demander |

Choix :

- **2 à 4 récepteurs, gain net suffisant** (voir l'exemple ci-dessus) : l'ArduSimple passif suffit ;
  le 1→4 couvre L5/E5a (1,1–1,7 GHz). Seul RF1 alimente l'antenne : le récepteur qui y est branché
  doit rester en marche (sinon tous les récepteurs perdent le signal) ; jarretières SMA de 15 cm
  fournies.
- **3 ou 4 récepteurs, câble court à moyen (pertes ≤ 5 dB)** : **TW164**. Sa grande isolation
  (42 dB) limite la diaphonie entre récepteurs, ce qui compte pour les comparaisons sur une même
  antenne (ligne de base nulle, essais NEAR / VBS).
- **3 ou 4 récepteurs, câble long (pertes > 5 dB)** : **TW165**, ses 10 dB compensent le câble ; sur
  câble court, vérifier qu'on ne dépasse pas le gain admis par les récepteurs.
- Connecteurs : à l'intérieur du boîtier, la **version SMA (B)**, reliée aux récepteurs par des
  jarretières RG-316 SMA–SMA, et une jarretière TNC ou N → SMA depuis la traversée d'antenne ; la
  version TNC ou N se monte plutôt en ligne, près de l'arrivée du câble.
- L'alimentation « Smart Power » des TW16x supprime le point faible des séparateurs simples : si le
  récepteur qui alimente l'antenne s'arrête, les autres prennent le relais.

### Câbles et connecteurs

| Liaison | Câble | Connecteurs | Remarque |
| --- | --- | --- | --- |
| Antenne → traversée du boîtier | LMR-240-UF (≤ 15 m) ou RTK-400 / LMR-400-UF (15–40 m), queues souples aux extrémités | **TNC mâle** côté antenne ; **N** ou **TNC** sur la traversée | README §3.2 ; ruban auto-amalgamant dehors |
| Traversée → parafoudre → séparateur | jarretière courte (≤ 30 cm) en **RG-316** ou LMR-100 | N ou SMA selon les appareils | courbures larges, pas de câble tendu |
| Séparateur → récepteurs | jarretières **RG-316** de 15 à 30 cm | **SMA mâle** (standard, pas RP-SMA) ; **u.FL** seulement si la carte n'a rien d'autre | l'u.FL supporte peu de branchements : le fixer, ne plus y toucher |
| Récepteurs → hub | USB blindé 20–50 cm, ferrite | selon la carte (USB-C, micro-USB) | verrouillage ou collier |
| Ethernet | Cat6 extérieur (gaine PE, anti-UV), ou blindé S/FTP | traversée **RJ45 IP67** | PoE possible pour déporter l'ensemble près de l'antenne |
| Secteur | H07RN-F 3 × 1,5 mm² | presse-étoupe M20 | disjoncteur 2 A en tête |
| Basse tension (13,8 V, 5 V) | 1,5 mm² (batterie : 2,5 mm²), embouts de câblage | borniers à vis ou à ressort | fusible 5 A sur le fil de batterie |

Adaptateurs : en éviter au maximum (≈ 0,2 dB et un point de faiblesse chacun) ; préférer des
jarretières aux bons connecteurs dès la commande.

## 9. Chaleur et perturbations électromagnétiques

### Chaleur : le soleil compte plus que l'électronique

Puissance dissipée dans le boîtier : ≈ 12 W de charge + ≈ 3 à 4 W de pertes des alimentations
(rendements 85–88 %) ≈ **16 W**. Échauffement d'un boîtier fermé, sans ventilation :
ΔT ≈ P / (k × S), avec k ≈ 5,5 W/(m²·K) pour un coffret plastique ou polyester et S sa surface :

| Boîtier (extérieur) | Surface | Échauffement par l'électronique |
| --- | --- | --- |
| 320 × 270 × 170 mm | ≈ 0,37 m² | ≈ +8 °C |
| 430 × 330 × 180 mm | ≈ 0,56 m² | ≈ +5 °C |

Ordre de grandeur (méthode de calcul usuelle des armoires), à vérifier sur place. Le soleil direct
ajoute bien davantage (+20 à +30 °C sur un coffret sombre) : **ombre, couleur claire, pare-soleil**
d'abord. Ventiler par des ouïes ou un ventilateur fait entrer humidité, poussière et insectes ; ne
le faire qu'au-delà de 45 °C intérieurs mesurés, avec ouïes filtrantes IP55 en bas et en haut. Le
format complet (400 × 300 × 160 mm intérieur) est conseillé même sans batterie : plus de surface,
plus d'écart entre les sources de chaleur. Laisser 15 à 20 mm au-dessus et au-dessous des
alimentations DIN, et ne rien poser au-dessus d'elles.

### Perturbations électromagnétiques : risque réel, maîtrisable

Le signal GNSS arrive à −130 dBm environ : très faible. Le préampli de l'antenne le relève **avant**
le boîtier, mais les cartes récepteurs, leurs jarretières et l'u.FL restent sensibles à ce qui
rayonne à côté d'eux :

- **alimentations à découpage** (DRC-60A, DDR-30G-5, HDR-60-12) : harmoniques et bruit large bande ;
- **Raspberry Pi 5 et SSD NVMe** : horloges, mémoire, lien PCIe à plusieurs GHz ;
- **USB 3.0** : bruit large bande jusqu'au GHz, connu pour gêner le GNSS (rester en USB 2.0) ;
- **modem 4G/5G** s'il y en a un : bandes proches (1,7–2,1 GHz), à éloigner d'au moins 1 m.

Mesures :

1. **Séparer** : zone énergie en haut, zone récepteurs à l'opposé, à 10–15 cm au moins du Pi et
   des alimentations ; le Pi entre les deux.
2. **Blinder la zone sensible** : récepteurs et séparateur dans un **petit coffret aluminium**
   (≈ 150 × 100 × 50 mm) relié à la terre, ou à défaut une cloison métallique ; plaque de fond
   métallique reliée à la terre.
3. **Câbles** : jarretières RG-316 à double tresse, USB blindés avec ferrite, ferrites aussi sur les
   fils 5 V et 13,8 V qui entrent dans la zone récepteurs ; pas de boucle de câble autour du Pi.
4. **Pi 5** : couper le WiFi et le Bluetooth s'ils ne servent pas (`dtoverlay=disable-wifi`,
   `dtoverlay=disable-bt`), SSD sur le HAT M.2 sous le Pi plutôt qu'en USB 3 ; un SSD externe se
   branche sur un **port USB 2.0** (noir) du Pi, dans un boîtier métallique (§10).
5. **Vérifier** : comparer le C/N0 relevé par la station et le hub (onglet Ciel) boîtier ouvert et
   fermé, Pi en charge et au repos ; une baisse de plus de 1 à 2 dB-Hz sur toutes les bandes signale
   une perturbation. Le mosaic a un **analyseur de spectre** intégré et les Unicore une détection de
   brouillage : à consulter à la mise en service.

Boîtier métallique ou plastique ? Le métal blinde mieux mais chauffe davantage au soleil : un coffret
**polyester clair** avec plaque de fond métallique à la terre et un **sous-coffret aluminium pour les
récepteurs** est le meilleur compromis.

## 10. Micro-ordinateur, SSD externe en USB 3, hub USB : choix et implantation complète

### Ce dont la base a besoin

La Station de RTK Community d'une base décode quelques flux RTCM, les renvoie vers trois casters au plus,
parle au hub et archive ≈ 1 Go par jour et par récepteur. Les calculs lourds (PPP, réseau, VBS) se
font sur le hub. **2 à 4 Go de mémoire suffisent** ; payer 8 ou 16 Go n'apporte rien ici, et la
pénurie de mémoire de 2026 a fait grimper ces versions plus que les autres.

### Raspberry Pi 5 ou Orange Pi

| | Raspberry Pi 5 (2 ou 4 Go) | Orange Pi 5 Pro (RK3588S) | Orange Pi 5 Plus (RK3588) |
| --- | --- | --- | --- |
| Processeur | 4 × Cortex-A76 | 4 × A76 + 4 × A55 | 4 × A76 + 4 × A55, plus de lignes PCIe |
| Réseau | 1 GbE, WiFi | 1 GbE, WiFi 5 | **2 × 2,5 GbE**, pas de WiFi |
| Stockage | HAT M.2 en option, USB 3 | **M.2 M-key sur la carte**, USB 3 | M.2 sur la carte, USB 3 |
| Alimentation | 5,1 V 5 A (USB-C ou broches 5 V) | 5 V 4 A (USB-C) | 5 V 4 A (USB-C) ; un adaptateur de Pi ne convient pas |
| Système | Raspberry Pi OS, suivi long | Orange Pi OS, Ubuntu, Debian ; Armbian communautaire | idem |
| Boîtier à clip DIN | **oui**, ≈ 10 € (ABS) | non standard : entretoises ou clip imprimé | idem |
| Prix constaté | 2 Go : **76,80 €** ; 4 Go : **136,80 €** (Kubii, octobre 2026) | 4 Go avec alimentation : ≈ 139 $ (Amazon US, avril 2026) | à vérifier à l'achat (import surtout) |

Choix :

- **Petite base à un récepteur, la moins chère** : Raspberry Pi 5 de 1 Go (50,94 €) ou Pi 4 de
  1 Go (41,70 €, Kubii octobre 2026), avec la box internet déjà en place. La station est un binaire
  Rust léger : 1 Go devrait suffire pour un ou deux récepteurs (à confirmer par la mesure mémoire à
  l'essai). C'est la configuration à proposer pour faire entrer de nouveaux membres.
- **Raspberry Pi 5 de 4 Go** (ou 2 Go pour une base à un ou deux récepteurs) : c'est la carte de
  référence de la Station de RTK Community, documentée, avec un boîtier DIN bon marché et une
  alimentation par les broches 5 V. **Conseillé.**
- **Orange Pi 5 Pro** : bonne solution de repli si le Pi 5 manque ou coûte trop. Son M.2 intégré
  évite à la fois le HAT et le SSD USB. En contrepartie : système moins suivi, numéros de broches
  GPIO différents (le script d'arrêt sur alarme de la DRC-60A est à adapter), alimentation par
  USB-C uniquement. La station se compile pour aarch64 comme sur le Pi, mais **n'a pas encore été
  essayée sur Orange Pi**.
- **Orange Pi 5 Plus** : seulement si deux ports Ethernet servent vraiment, par exemple un réseau
  séparé pour des récepteurs en Ethernet (mosaic).
- L'**Orange Pi 5 Max / 5 Ultra** n'apporte rien de plus pour une base (WiFi 6E, vidéo).

### SSD externe en USB 3

Avantages : se change sans rien démonter, ne demande pas de HAT, laisse le Pi dans son boîtier DIN.
Risque : **l'USB 3 rayonne un bruit large bande qui couvre L1 et L2**. Une étude sur ordinateur
portable a mesuré une gêne du GPS avec un SSD/USB 3 à environ 60 cm de l'antenne. Ici l'antenne est
dehors, après son préampli, mais les cartes récepteurs et leurs jarretières sont dans le même
boîtier.

Mesures, de la plus efficace à la moins efficace :

1. **Brancher le SSD sur un port USB 2.0 (noir) du Pi**. Le débit tombe à ≈ 35–40 Mo/s, bien
   au-delà du besoin d'une base (quelques ko/s par récepteur), et la source de bruit disparaît.
   C'est le réglage conseillé.
2. Si l'USB 3 est gardé : SSD dans un **boîtier aluminium**, câble court (≤ 30 cm) à **double
   blindage** avec ferrite, côté zone calcul, à **20–30 cm au moins** des récepteurs et de l'autre
   côté de la cloison métallique (§9).
3. Pont USB–SATA ou USB–NVMe **compatible UASP sous Linux** : puces ASMedia (ASM235CM,
   ASM1153E/ASM225) ; RTL9210 à jour de son micrologiciel ; éviter les boîtiers RT9210 et PL2773,
   connus pour leurs échecs UASP sur le Pi 5. En cas de souci, le quirk `usb-storage.quirks=VID:PID:u`
   force le mode simple.
4. **Courant** : un SSD peut demander ≈ 1 A au démarrage. Le Pi 5 alimenté hors USB-PD limite ses
   ports à 600 mA en tout : `usb_max_current_enable=1` dans `config.txt` (la DDR-30G-5 fournit 6 A).
   Ne jamais brancher le SSD sur le hub des récepteurs.
5. Capacité : **256 à 500 Go** (un an d'archives RTCM de deux récepteurs ≈ 730 Go ; la station
   purge les plus anciennes). Démarrage du Pi 5 sur USB sans réglage particulier ; `USB_MSD_STARTUP_DELAY`
   dans l'EEPROM si le disque n'est pas prêt au démarrage à froid.

Alternative sans rayonnement USB 3 : le NVMe du **HAT M.2** (Pi 5) ou de l'Orange Pi 5 Pro, sous la
carte, comme au §8.

### Hub USB des récepteurs

**USB 2.0 industriel**, boîtier métal, alimenté par bornier à vis en 7–24 V (donc directement sur
le 13,8 V de la DRC-60A), montage DIN ou mural :

| Modèle | Ports | Alimentation | Montage | Prix constaté |
| --- | --- | --- | --- | --- |
| StarTech ST4200USBM | 4 × USB 2.0, protection ESD | 7–24 V bornier | DIN, mur, table | ≈ 84 $ |
| Coolgear USBG-7DU2 | **7 × USB 2.0 à vis de verrouillage** | 7–24 V bornier | DIN, mur | ≈ 82 $ |
| Tripp Lite U223-004-IND-1 | 4 × USB 2.0 | bornier 3 points | DIN, mur | ≈ 78 $ |
| ICP DAS USB-2560 | 4 × USB 2.0 | **10–30 V** bornier | DIN, 33 × 80 × 107 mm, 0–70 °C | sur demande |

- Quatre récepteurs : **ST4200USBM** ; prévoir l'avenir ou verrouiller les câbles : **USBG-7DU2**.
- Brancher le hub sur l'**autre port USB 2.0** du Pi, le SSD sur le premier : rien en USB 3 dans le
  boîtier.
- Récepteurs identifiés par leur numéro de série (règle udev, §8).

### Implantation : rail DIN, plaque de fond, ou les deux

Les alimentations Mean Well DRC-60A et DDR-30G-5 n'existent qu'en DIN : une plaque de fond seule
garde donc au moins un **court rail pour l'énergie**.

| Élément | Sur rail DIN | Sur plaque de fond |
| --- | --- | --- |
| Disjoncteur, parafoudre, DRC-60A, DDR-30G-5, borniers | rail 1 (≈ 170 mm) | **rail court** vissé sur la plaque (≈ 170 mm) |
| Raspberry Pi 5 | boîtier à clip DIN (Waveshare PI5-CASE-DIN-RAIL-B ou équivalent, ≈ 10 €) ; refroidisseur actif officiel si le boîtier le permet | entretoises M2.5 de 10 mm, refroidisseur actif officiel |
| Orange Pi 5 Pro / Plus | clip DIN imprimé en 3D sous une platine (pas de boîtier DIN courant) | entretoises M2.5 (vérifier l'entraxe des trous sur le plan de la carte) |
| SSD externe | support imprimé à clip DIN, collier | collier ou bride vissée, jamais pendu au câble |
| Hub USB | clip DIN fourni | pattes de fixation murale fournies |
| Récepteurs + séparateur | **sous-coffret aluminium** (§9) sur clip DIN | même sous-coffret, vissé |
| Batterie 7 Ah | en bas, sanglée | idem |

Conseil : **plaque de fond métallique reliée à la terre + deux rails TS35** (§4). Rail 1 en haut pour
l'énergie ; rail 2 au milieu pour le Pi (ou l'Orange Pi), le SSD et le hub ; en bas, le sous-coffret
des récepteurs et la batterie. Le calcul se trouve ainsi entre l'énergie et la réception, et le
SSD reste du côté opposé aux récepteurs.

Ordre sur le rail 2, de gauche à droite : arrivée Ethernet, Pi (≈ 90–100 mm selon le boîtier,
estimation), SSD (≈ 60–80 mm), hub (≈ 35–80 mm selon le modèle), passage des câbles vers le
sous-coffret. Total ≈ 250–300 mm : le format intérieur 400 × 300 × 160 mm (§5) convient.

### Nomenclature complémentaire

| Élément | Référence | Prix |
| --- | --- | --- |
| Micro-ordinateur | Raspberry Pi 5 4 Go (2 Go possible) | 136,80 € (2 Go : 76,80 €), Kubii octobre 2026 |
| ou | Orange Pi 5 Pro 4 Go | ≈ 139 $ avec alimentation (Amazon US, avril 2026) |
| Boîtier DIN du Pi 5 | Waveshare PI5-CASE-DIN-RAIL-B ou équivalent | ≈ 10 € |
| Refroidisseur | Active Cooler officiel (Pi 5) | estimation 5–6 € |
| SSD externe | SATA ou NVMe 256–500 Go, boîtier aluminium, pont ASMedia | estimation 40–70 € |
| Câble USB court double blindage + ferrites | — | estimation 10–15 € |
| Hub USB 2.0 industriel | StarTech ST4200USBM ou Coolgear USBG-7DU2 | ≈ 80–85 $ |
| Câble USB-C à bornier (Orange Pi sur la DDR-30G-5) | — | estimation 5 € |

Prix « estimation » : non constatés sur une page marchande, à vérifier.

## 11. Variantes à essayer sur d'autres sites : secours 4G, base « routeur seul »

Pas retenues pour la base de référence (local aux murs épais, sans réception 4G), mais utiles pour
d'autres membres du réseau.

### Secours internet par la 4G

Un routeur 4G industriel entre la box et la base bascule seul sur le réseau mobile quand la box ou
le courant tombe. Exemple : **Teltonika RUT241** (4G Cat 4, WiFi, deux ports Ethernet, bascule
automatique), **9–30 V continu** donc branché directement sur le 13,8 V de la DRC-60A, boîtier
aluminium 83 × 25 × 74 mm sur rail DIN, de −40 à +75 °C ; 175 à 230 € constatés.

- Câblage : box → WAN du routeur → LAN → Pi. La station se reconnecte d'elle-même aux casters et au
  hub ; le tunnel WireGuard suit le changement d'adresse.
- Antennes 4G **dehors**, à plus d'un mètre de l'antenne GNSS (bandes voisines, §9).
- En 4G, les connexions entrantes sont impossibles (CGNAT) : un caster hébergé derrière ce lien
  n'est plus joignable par les rovers sans relais à adresse publique (petit serveur WireGuard loué).
- Débit d'une base : quelques ko/s par flux, un forfait data modeste suffit pour un secours.
- Alternative UniFi : module 5G de secours à 89 €, mais il faut une passerelle UniFi (≈ 250 €) et
  une alimentation PoE 48 V secourue.
- Le client NTRIP intégré à RutOS (paquet optionnel) sert dans l'autre sens : il reçoit des
  corrections et les envoie à un récepteur rover branché en série (modèles à port RS232/USB :
  RUT955/956, TRB142…). Utile pour un engin ou un rover fixe, pas pour une base.

### Base « routeur seul » : conteneur sur Teltonika RUTC

Les routeurs Teltonika de la série **RUTC (RUTC40, 41, 42, 50)** acceptent Docker en paquet : la
Station de RTK Community peut y tourner en conteneur, avec un récepteur en USB. Plus de Pi, alimentation
9–30 V protégée, 4G et Ethernet dans le même boîtier. **Mais un RUTC coûte de l'ordre de 600 €** :
dix fois un Pi de 1 Go, de quoi freiner l'entrée dans le réseau. À réserver aux sites isolés sans
internet filaire, où il remplace à la fois le Pi, le routeur 4G et l'alimentation.

- Stockage Docker et archives sur une clé ou un SSD **en ext4** (FAT32 et exFAT refusés), hors de
  la mémoire flash du routeur.
- Récepteur en USB, hub USB si une clé occupe le port ; **désigner chaque récepteur par son numéro
  de série**, pas par un motif de nom de port, dès qu'il y en a plus d'un.
- Accès à l'interface par VPN seulement.
- Mise en œuvre : `deploy/station/conteneur/` (construction de l'image arm64, script de démarrage
  en `sh` BusyBox, reprise par cron après un redémarrage USB). S'essaie d'abord sur un Raspberry
  Pi 5 avec Docker (même architecture) ; adapté à une petite base à un ou deux récepteurs.

## Sources

- Mean Well HDR-60-12 : 12 V 4,5 A, 52,5 × 54,5 × 90 mm (RS, Rapid).
- Mean Well DRC-60A : 13,8 V 2,8 A + 1,5 A batterie, fonction onduleur, 40 × 90 × 100 mm, alarmes
  « batterie faible » et « secteur présent » (Electrokit, Farnell, Prof-Elec).
- Mean Well DDR-30G-5 : 9–36 V → 5 V 6 A, réglable 4,5–5,5 V, 35 × 54,5 × 90 mm (RS, Rapid, TME).
- ArduSimple, séparateurs passifs : https://www.ardusimple.com/product/gps-gnss-antenna-signal-splitter/ et https://www.ardusimple.com/product/1-to-4-gps-gnss-antenna-signal-splitter/
- Hager SPB715D : CCTP Hager « Parafoudres T2 autoprotégés » (2023), https://assets.hager.com/step-content/P/HA_40077719/Document/std.lang.all/Hager_CCTP_Parafoudres_T2_autoprotege_2023.pdf
- Prix Raspberry Pi 5 en France (Kubii, octobre 2026) : https://next.ink/briefs/le-brief-du-2-octobre-2026/
- Orange Pi 5 Pro / 5 Plus / 5 Max : https://www.cnx-software.com/2024/04/12/orange-pi-5-pro-low-cost-rockchip-rk3588s-sbc-16gb-lpddr5-ram-dual-hdmi/ et https://www.issoh.co.jp/tech/details/8892/
- USB 3 et GNSS : https://newnex.com/usb-interference.php (d'après l'étude Intel sur l'USB 3.0) ; Lin et al., Feng-Chia University, 2014 (SSD/USB 3.0 et GPS)
- Ponts USB–SSD sur Pi 5 (UASP) : https://industrialmonitordirect.com/blogs/knowledgebase/raspberry-pi-5-usb-30-uasp-enclosure-fallback-fix
- Hubs USB 2.0 industriels : StarTech ST4200USBM (CDW), Coolgear USBG-7DU2 (coolgear.com), Tripp Lite U223-004-IND-1, ICP DAS USB-2560 (ipc2u.com)
- Tallysman TW164 et TW165 : fiches techniques (Farnell, Navtech) ; versions B en SMA, TNC ou N (Mouser).
