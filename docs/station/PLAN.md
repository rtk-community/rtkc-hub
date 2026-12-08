# Station de RTK Community et Rover de RTK Community — toute la chaîne, de la base au rover

> **Priorités (propriétaire, 2/11, 02:59)** : le hub et le caster d'abord, cœur du système.
> Station : le socle et le client de l'API sont faits ; la suite reprendra après le hub.
> Rover : d'abord un **contrat d'API dédié aux rovers** (comme celui des stations), côté hub ;
> les interfaces logicielles (applications, PWA) seulement une fois le chantier du hub terminé.
> `rover-core` (R1, fait le 2/11) reste en l'état, comme banc d'essai du futur contrat.

Plan du 2 novembre 2026. Module voisin du hub, dans le même dépôt, mais **séparé** : ses propres
crates, ses propres images Docker. Il parle au hub par l'API des stations v1
(`docs/contrat-api/`) et à n'importe quel caster par NTRIP.

## Pourquoi un logiciel de station neuf

**Fait le 7/11 (S1, première tranche)** : le compte Station lit les demandes système
sur un fichier ordinaire et valide les octets exacts avant leur transmission au service root.

La bascule A/B publie et synchronise son marqueur de reprise avant le changement de version.

RTKBase rend un vrai service, mais son noyau limite ce qu'on peut construire dessus : un pipeline
unique fait de processus `str2str` (RTKLIB) pilotés par des scripts, un récepteur par machine,
une configuration en fichiers texte, et une supervision limitée à ce que ces processus exposent.
Station de RTK Community repart d'un cœur en Rust, déjà éprouvé dans le hub :

- `gnss-codec` : tramage et décodage RTCM 3 (MSM, éphémérides, 1005/1006/1033, SSR) ;
- `ntrip` : client et source NTRIP v1/v2 ;
- `gnss-engine` : PPP/PPP-AR, contrôle qualité, ligne de base, simulateur.

**Séparation avec le fork RTKBase d’un agent.** Les deux projets ne partagent que le **contrat
d'API** (`docs/contrat-api/`, neutre, prévu pour être proposé en amont). Aucun code n'est copié
de RTKBase ni de son fork, et aucune amélioration proposée par un agent pour RTKBase n'est reprise
ici sans décision explicite. Station de RTK Community n'est pas une branche de RTKBase.

## Deux éditions, un cœur, en tandem

**Tout est gratuit et libre (AGPL-3.0), pour les deux éditions comme pour le rover.** La différence
n'est pas un prix ni une licence mais un usage : une édition **conviviale**, ludique et accessible
au plus grand nombre, et une édition **Master** à usage professionnel. Aucune fonction n'est
réservée à un abonnement ; ce que l'édition conviviale ne propose pas, elle le laisse au Master
pour rester simple.

| | **Station** (édition conviviale, pour le plus grand nombre) | **Station Master** (édition professionnelle) |
| --- | --- | --- |
| Public | particulier, club, agriculteur, école | réseau professionnel, géomètre, collectivité, exploitant |
| Mise en route | assistant en trois étapes : brancher le récepteur → fixer la position → se relier au caster ; détection automatique du récepteur | configuration complète, profils, import/export, déploiement en flotte |
| Récepteurs | un récepteur | plusieurs récepteurs par machine (banc, redondance) |
| Sorties | un caster (Hub de RTK Community ou autre) | plusieurs casters, bascule, serveur TCP et petit caster local pour les rovers du site, fichiers RTCM et RINEX |
| Position de la base | moyenne guidée, ou PPP avec les corrections du hub | PPP-AR, contrôle par le réseau du hub, historique, alertes de dérive |
| Interface | une page claire : grand voyant d'état, ciel, explications, progression (« votre base a servi N heures, M rovers »), carte du réseau | console complète : pipelines, messages RTCM, journaux, alertes, métriques Prometheus, comptes et rôles |
| API locale | lecture | lecture et écriture, jetons |

« En tandem » veut dire :

- **un seul cœur** : même code, mêmes formats. L'édition est choisie par le binaire lancé
  (`rtkc-station` ou `rtkc-station-master`) et décide de ce que la configuration peut
  demander et de l'interface servie, pas une fourche du code ;
- **une seule configuration** : un fichier `station.toml` versionné. Une Station passe en Master
  sans migration, et un Master peut exporter une configuration simple pour une Station ;
- **coopération sur un site** : un Master peut superviser plusieurs Stations d'un même site (club,
  exploitation, bâtiment) par leur API locale, et leur servir de relais vers le hub ;
- **même API vers le hub** pour les deux, avec les mêmes règles que le client : HTTPS
  vérifié avec l'AC du hub, adresse numérique, jeton 0600, cadences, journal durable des
  intentions, consultation sans effet des acquittements.

## Architecture du cœur (`crates/station-core`)

| Module | Rôle |
| --- | --- |
| `config` | `station.toml` validé ; secrets à part (fichier 0600) ; jamais de secret dans un journal |
| `input` | sources d'octets : port série, TCP client ou serveur, fichier ou rejeu, client NTRIP (relais), simulateur |
| `frame` | tramage RTCM 3 et statistiques par type ; reconnaissance UBX ou Unicore pour le passage tel quel |
| `pipeline` | bus interne : une entrée vers N sorties ; règles de réécriture (1005/1006/1033 depuis la configuration, types retirés, décimation) |
| `output` | source NTRIP v1/v2 vers un ou plusieurs casters (règles de reconnexion du document 7), serveur TCP, caster local (Master), fichiers (Master) |
| `receiver` | profils de configuration des récepteurs : u-blox F9P/X20P (UBX-CFG-VALSET), Unicore UM980/UM982 (commandes), Septentrio plus tard. Toujours **prévisualisés**, appliqués seulement sur confirmation |
| `survey` | position de la base : moyenne, PPP avec les corrections SSR du hub (`gnss-engine`), contrôle de position du hub |
| `hub` | client de l'API des stations v1 : découverte, état, événements en lecture longue, contrôle de position, conseils, métadonnées, télémétrie, déclaration de référence, consultation d'opération |
| `health` | santé de la machine et du récepteur (température, sous-tension, erreurs série, débit) pour la télémétrie (document 8) |
| `api` | API HTTP locale (axum), mêmes conventions JSON que le hub, servie aux deux interfaces |

Binaires : `rtkc-station` (Station) et `rtkc-station-master` (Master), construits à
partir du même cœur. Images Docker : `rtkc-station` et `rtkc-station-master`, arm64 et
amd64. Accès au port série par `devices:` dans Compose, et rien d'autre de l'hôte.

## Rover de RTK Community — l'application des rovers (2/11, 02:03 et 02:12)

Troisième maillon de la chaîne : base (Station de RTK Community) → caster et réseau (Hub de RTK Community) →
**rover**. L'application relie le récepteur GNSS du rover aux corrections du réseau, montre la
qualité de la position et **la redistribue aux logiciels de terrain** (SW Maps, QField, QGIS…).

### Exigences du propriétaire (2/11, 02:12)

- **Tout téléphone**, y compris hors Android de Google : Huawei par exemple.
- **Gratuit et libre**, partout : il n'y a que deux niveaux, convivial et Master.
- Liaisons avec le récepteur : **USB, série, Bluetooth classique et Bluetooth basse consommation**.
- **Compatible avec SW Maps, QGIS/QField, etc.**

### Matériel visé pour le moment : le rover fait maison, dans l'esprit de Centipède (2/11, 02:17)

Le montage de référence est celui de la documentation Centipède : une carte **ZED-F9P** (Drotek,
ArduSimple, SparkFun…) dans un boîtier fermé, reliée au téléphone **en USB OTG** ou **en Bluetooth
classique par un module HC-05/HC-06** sur l'UART, ou par **un ESP32** sur l'UART (« rover v6 »,
Bluetooth). Le téléphone reçoit le NMEA et renvoie les RTCM par la même liaison ; c'est ce que font
aujourd'hui SW Maps, GNSS Master ou RTKGPS+ sur ce montage. Ensuite les cartes **UM980** du banc.

Conséquences pour l'application :

- liaisons prioritaires : **USB série** (F9P en USB natif, ou CP210x/CH34x/FTDI) et **Bluetooth
  classique SPP** (HC-05/HC-06, ESP32), puis Bluetooth basse consommation (ESP32) et TCP ;
- l'application tient seule la liaison et **redistribue** le NMEA aux logiciels de terrain (serveur
  NMEA local, position fictive) : on garde SW Maps, QField, QGIS sans conflit sur le port ;
- **profils du récepteur** pour ce montage : sorties NMEA (GGA, GST, RMC, GSA, GSV), cadence,
  débit de l'UART relié au module Bluetooth (115 200 bauds), entrée RTCM. Ils équivalent aux fichiers
  de configuration publiés par Centipède, sont **affichés avant** d'être appliqués, et ne sont envoyés
  au récepteur qu'avec la confirmation de l'utilisateur ;
- assistant de montage dans la version conviviale (schéma de câblage, choix de la liaison,
  vérification « le récepteur parle », « les corrections arrivent », « fixe ») ;
- **plus tard, en option** : un micrologiciel libre pour l'ESP32 du rover (Bluetooth classique et
  basse consommation, Wi-Fi), qui pourrait aussi se relier lui-même au caster par le partage de
  connexion du téléphone. Il ouvrirait l'iPhone et HarmonyOS NEXT, qui n'ont pas de Bluetooth
  classique ouvert ou d'application Android, en passant par la basse consommation ou le Wi-Fi.

### Référence : GNSS Master (captures du propriétaire, 3/11)

L'application que le propriétaire utilise aujourd'hui sur le rover. Ce que Rover de RTK Community en
reprend, et où :

| GNSS Master | Application web (`/rover`, 3/11) | Application Android (jalon 3, première version le 3/11) | Ordinateur (`rtkc-rover`) |
| --- | --- | --- | --- |
| Récepteur en Bluetooth LE | Web Bluetooth : Nordic UART, HM-10, Microchip, u-blox SPS | oui | — |
| Récepteur en Bluetooth classique | Web Serial (SPP), appairage dans les réglages | oui | port série du système (`/dev/rfcomm0`, `COM5`) |
| Récepteur en USB série | WebUSB : CDC-ACM, CP210x, CH34x, FTDI (pas PL2303) | oui | port série |
| Récepteur en TCP/IP | impossible dans un navigateur | oui | oui |
| Corrections : client NTRIP, plusieurs casters enregistrés | bases du hub seulement (passerelle WebSocket) : conseillée, `NEAR`, VBS, base nommée | client NTRIP v1/v2, plusieurs casters | client NTRIP |
| Hauteur d'instrument | oui (point au sol, relevé) | oui (position fictive et affichage) | à faire |
| Position fictive (mock location) | impossible | oui | sans objet |
| Sortie vers SW Maps | impossible | position fictive et serveur NMEA local | serveur NMEA TCP, gpsd |
| Sortie : serveur NTRIP (téléphone comme base) | impossible | oui (trames RTCM 3 ou flux brut, NTRIP 1 ou 2, TLS) | oui (`[ntrip_server]`) |
| Sortie : client ou serveur TCP | impossible | serveur et client NMEA TCP | serveur et client NMEA TCP, UDP, gpsd |
| Tout reconnecter, arrêter | oui, avec reprise automatique de la liaison | oui | service |
| (SW Maps) relevé de points | relevé moyenné, CSV, GeoJSON | relevé moyenné, CSV, GeoJSON ; ou SW Maps, QField | par QGIS |

### Ce que cela impose (vérifié le 2/11)

- **Huawei** : deux cas. Les téléphones sous EMUI ou HarmonyOS 4 et antérieurs font tourner des
  applications Android, mais sans services Google. HarmonyOS 5 et suivants (« NEXT ») n'exécutent
  plus aucune application Android : seules les applications natives (ArkTS, Cangjie) y tournent.
  Conséquence : l'application Android n'utilise **aucun service Google** (ni Play Services, ni
  Firebase, ni localisation fusionnée de Google), ce qui la rend aussi publiable sur F-Droid, et
  HarmonyOS NEXT demande une application propre.
- **Navigateur** : Chrome sur Android prend en charge Web Serial sur Bluetooth classique (RFCOMM)
  depuis 2025 ; Web Serial complet arrive avec Chrome 148 (2026), mais les ports série filaires n'y
  apparaissent qu'avec Android 17 et sur les appareils qui les exposent (vérifié le 3/11). L'USB
  passe donc par **WebUSB**, présent dans Chrome sur Android depuis longtemps, avec des pilotes
  écrits dans l'application (CDC-ACM, CP210x, CH34x, FTDI), comme le fait une application native ;
  le Bluetooth basse consommation passe par Web Bluetooth. Safari et Firefox n'ont aucune de ces
  interfaces. Toutes exigent une page HTTPS. La position fictive, la sortie vers SW Maps ou QField
  et le serveur NTRIP restent hors de portée d'une page web : application Android.
- **iPhone** : pas de Bluetooth classique hors accessoires certifiés MFi ; Bluetooth basse
  consommation possible.
- **Redistribution** : la « position fictive » d'Android (mock location) fait profiter toutes les
  applications de la position corrigée, mais elle ne transmet pas l'état de la solution (fixe,
  flottant) ni les précisions. D'où une seconde voie, **NMEA sur réseau local** : QField lit le NMEA
  par Bluetooth, TCP, UDP ou port série (GGA, RMC, GSA, GSV, GST, VTG, HDG, HDT) et met en garde
  contre deux applications sur une même liaison ; SW Maps accepte une source NMEA réseau ; QGIS
  de bureau lit gpsd, un port série ou TCP.

### Architecture

**`rover-core`, en Rust**, un seul cœur pour toutes les cibles :

- **Liaison avec le récepteur** : USB série (CDC-ACM, CP210x, CH34x, FTDI), Bluetooth classique
  (SPP), Bluetooth basse consommation (profils série courants : Nordic UART et ceux des récepteurs
  du marché), TCP ou Wi-Fi, port série d'ordinateur. Le transport est fourni par la plateforme ; le
  cœur reçoit et envoie des octets.
- **Corrections** : client NTRIP v1/v2 (sans relais WebSocket pour les applications natives),
  GGA envoyée au caster pour que NEAR et VBS choisissent la base la plus proche, reconnexion selon
  le document 7.
- **Lecture du récepteur** : NMEA (GGA, GST, GSA, GSV, RMC) et UBX ; état de la solution, âge des
  corrections, précisions, satellites.
- **Redistribution** :
  - position fictive Android ;
  - serveur NMEA TCP et UDP sur le téléphone (`127.0.0.1` et réseau local), pour SW Maps, QField
    et le QGIS d'un ordinateur voisin ;
  - sur ordinateur, un port gpsd et un port série virtuel pour QGIS.
  Le flux NMEA redistribué conserve GGA, GST, RMC, VTG, GSA et GSV pour que l'état de la solution et
  les précisions arrivent jusqu'au logiciel SIG.
- **Relevé** (Rover Master) : points, codes et attributs, implantation, exports CSV, GeoJSON, DXF,
  journal de qualité.

**Applications** (interfaces minces sur ce cœur) :

| Cible | Forme | Liaisons | Distribution |
| --- | --- | --- | --- |
| Android, avec ou sans services Google (Huawei EMUI et HarmonyOS ≤ 4, /e/OS, LineageOS, GrapheneOS…) | application native Kotlin + `rover-core` (bibliothèque partagée) | USB, Bluetooth classique et basse consommation, TCP | **F-Droid** et APK direct ; Play Store et AppGallery en option |
| HarmonyOS NEXT (5 et suivants) | application native ArkTS + `rover-core` (module natif) | Bluetooth classique et basse consommation, USB, TCP | AppGallery (compte développeur Huawei) |
| iPhone, iPad | application native Swift + `rover-core` | Bluetooth basse consommation, TCP ; Bluetooth classique seulement MFi | App Store (compte Apple et Mac nécessaires) |
| Ordinateur (Linux, Windows, macOS) | programme `rtkc-rover` + interface web locale | série, USB, Bluetooth (port série du système), TCP | binaires et paquet Docker ; serveur gpsd et NMEA TCP pour QGIS |
| Tout navigateur | application web (PWA) | sur Chrome et Edge : USB par WebUSB (Android, câble OTG), Bluetooth classique par Web Serial, Bluetooth basse consommation par Web Bluetooth, port série sur ordinateur ; ailleurs, consultation seulement | servie par le hub et par Station Master |

Tout est gratuit et libre (AGPL-3.0), y compris les applications natives ; aucune bibliothèque fermée
ni service de pistage. « Libre » ne désigne pas une version à part : sur chaque cible, il y a les deux
mêmes niveaux que pour la station, **Rover** (convivial, pour le plus grand nombre : « Relier », grand voyant
autonome, flottant ou fixe, distance à la base, relevé de points) et **Rover Master** (chantiers,
codes, implantation, exports, plusieurs casters).

**Liens avec le hub, par des API publiques seulement** : sourcetable et carte des bases, point de
montage le plus proche, santé et fraîcheur d'une base. Le rover se présente avec son propre
user-agent. Les identifiants NTRIP restent sur l'appareil, jamais dans un journal.

### Jalons rover

1. `rover-core` : client NTRIP, GGA, lecture NMEA et UBX, serveur NMEA TCP et UDP, essais avec
   `gnss-sim rover` et un faux récepteur rejouant un enregistrement.
2. `rtkc-rover` pour ordinateur : port série, TCP, gpsd et NMEA TCP pour QGIS. Fait (3/11) :
   sortie `kind = "gpsd"` (port 2947 : JSON TPV/SKY ou NMEA brut selon `?WATCH`, ce que demande
   QGIS), à essayer avec QGIS sur le matériel du propriétaire.
3. Android sans services Google : USB, Bluetooth classique et basse consommation, position fictive,
   serveur NMEA pour SW Maps et QField ; construction reproductible pour F-Droid. Première version
   (3/11) : `android/` (Kotlin, vues du système, aucune bibliothèque AndroidX) et `espace-rover/rover-android`
   (pont JNI vers `rover-core`) ; écran de GNSS Master (liaison USB, Bluetooth, BLE, TCP ; casters
   enregistrés et liste des points de montage ; position fictive ; serveur NMEA ; hauteur
   d'instrument ; reprise automatique ; service de premier plan). APK de débogage construit par la CI
   (`android.yml`) ; à essayer sur le téléphone du propriétaire. Puis, le même jour, dans
   `rover-core` (donc aussi `rtkc-rover`) : sortie « serveur NTRIP » (le récepteur sert de base :
   trames RTCM 3 seules ou flux brut, NTRIP 1 `SOURCE` ou 2 `POST`) et NTRIP sur TLS pour le client
   comme pour la sortie ; sortie « client TCP » (NMEA envoyé à un serveur distant) ; relevé de points
   dans l'application (mêmes calculs et colonnes que l'application web). Reste : construction F-Droid.
4. PWA : consultation, choix de la base, Web Serial sur Chrome Android et ordinateur. Fait (3/11) :
   `/rover`, liaisons USB (WebUSB), Bluetooth classique et basse consommation, hauteur
   d'instrument, relevé de points moyennés, exports CSV et GeoJSON ; à essayer avec les récepteurs
   du propriétaire (page HTTPS nécessaire).
5. iPhone et HarmonyOS NEXT : quand le propriétaire aura décidé des comptes développeur
   (Apple : compte et Mac ; Huawei : compte AppGallery et DevEco Studio).

Les essais avec SW Maps, QField et QGIS se font sur du matériel du propriétaire, après le 6/11 et
avec son accord ; d'ici là, le flux NMEA redistribué est vérifié par des essais automatiques
(phrases attendues, sommes de contrôle, cadence).

## API pour développeurs (2/11, 02:19)

Drones et autres applications qui s'appuient sur l'ensemble hub, caster, stations et rovers : plan
dans `docs/api-developpeurs/PLAN.md` (API des applications côté hub, API locale du rover, MAVLink,
post-traitement PPK avec le RINEX de la base, bibliothèques Rust, C, Python, JavaScript, Kotlin,
Swift).

## Contraintes

- **Pas d'essai matériel ni de commande série vers un vrai récepteur** avant la fin de la campagne
  PPP protégée (6/11/2026, 13:20:56 UTC), et ensuite seulement sur un récepteur désigné par le
  propriétaire. Jusque-là : simulateur (`gnss-sim`), rejeu de flux enregistrés et caster local.
- Ni la station d'essai (RTKBase), ni les bases STN en service ne sont touchés. Aucune coordonnée privée dans
  les essais ou les journaux.
- Licence BSD-2 comme le hub ; pas de code de RTKBase.

## Jalons

1. **Socle** : crates `station-core` et `station`, `station.toml`, entrées TCP, fichier et
   simulateur, tramage, sortie source NTRIP avec reconnexion (document 7), API locale `/status`,
   image Docker. Essai : simulateur → station → caster local → le QC du hub voit la base.
2. **Hub** : client de l'API des stations (HTTPS, AC du hub, événements, contrôle de position,
   télémétrie), injection 1005/1033 depuis la configuration, interface Station v0 (voyant, ciel,
   assistant). Essai d'interopérabilité dans `scripts/e2e.sh`.
3. **Récepteurs, en simulation** : port série, profils u-blox et Unicore générés et vérifiés par
   des tests (commandes attendues), jamais envoyés à un vrai récepteur avant le 6/11. Master :
   plusieurs sorties, bascule, fichiers RTCM, métriques.
4. **Position** : levé par PPP avec les corrections du hub ; Master : flotte de site, comptes et
   rôles, export de configuration.
5. **Après le 6/11** : essais sur un récepteur dédié, avec l'accord du propriétaire.
6. **Decipede** (lot G, inscrit le 4/11) : le hub sert `config.json`, reçoit la télémétrie et
   expose le manifeste OTA des stations Decipede (firmware RP2350 + UM980 de l'auteur du caster),
   qui deviennent des bases de premier rang dans le back-office ; la Station reprend l'AGC,
   l'alarme d'inclinaison, la page sans JavaScript et le NTP sur PPS. Détail :
   `docs/audit-bkg-3-novembre.md` § 7 (lot G) et `docs/decipede-et-rtkc.md`.
7. **Firmware et configuration des récepteurs** (lot H, inscrit le 4/11) : mise à jour des
   firmwares et modification de la configuration depuis le hub ou la Station, sur ordre d'un
   opérateur, sans u-center, RxTools ni UPrecise — Septentrio d'abord (procédure SUF documentée),
   Unicore ensuite (protocole ouvert de Decipede), u-blox pour la configuration (VALSET/VALGET),
   son firmware restant fermé ; sous-onglets « État / Configuration / Firmware » dans l'onglet
   Récepteur. **Versions de la Station en OTA** : hébergées et signées par le hub, plans de
   déploiement par lot et par heure (canari, fenêtre, seuil d'échecs), bascule A/B avec retour
   arrière si la station ne rend pas compte dans les 5 min. Détail :
   `docs/audit-bkg-3-novembre.md` § 7 (lot H). **Tranche 1 faite le 4/11** (contrat 17 :
   installation systemd, lanceur, hub et back-office), **Docker fait le 4/11** ;
   **Septentrio SUF fait le 4/11 soir** (`station-core/src/firmware.rs`, `--upgrade-firmware`,
   doublure `--simulate-septentrio`, e2e ; format de `lif, Identification` à confirmer sur un vrai
   récepteur) ; **Unicore UM980 fait le 4/11 soir** (`firmware_unicore.rs`, protocole du
   chargeur série repris de Decipede, doublure `--simulate-unicore`, e2e ; `RESET` logiciel à la
   place de la ligne de remise à zéro : à confirmer sur le banc) ; **u-blox, aperçu différentiel
   VALGET fait le 4/11 soir** (`ubxcfg.rs`, `--diff-profile`, aperçu avant `--apply-profile`,
   doublure `--simulate-ublox`, e2e) ; **retour arrière u-blox fait le 4/11 soir** (valeurs en
   vigueur sauvegardées avant l'envoi, `--restore-profile`) ; **dépôt de firmwares sur le hub et
   ordre hub → Station faits le 4/11 soir** (contrat 18 : manifeste signé, double accord
   `receiver_updates` + portée `receiver:update`, exécution hors chaîne par le code 77, rapport,
   alerte) ; **sous-onglets Récepteur faits le 4/11 soir** (back-office : Bases › Récepteurs, et
   fiche de base › Récepteur › État / Configuration / Firmware ; Station Master : état du firmware
   par récepteur) ; reste l'essai sur vrais récepteurs (banc, propriétaire présent).
8. **Correction de la coordonnée sur décision du propriétaire** (fait le 4/11) : bouton
   « Appliquer la correction » dans l'interface, protégé par le code d'action
   (`secrets/action-code`) ; déclaration au hub d'abord, `station.toml` réécrit sur place (copie
   gardée), relance (code 76) ; la 1005 qui suit devient la référence du hub. Détail :
   `docs/contrat-api/09-controle-position.md`, module `station-core/src/correction.rs`.

9. **Authentification forte des opérations sensibles** (demande du 4/11, 17 h 44, Master) :
   aujourd'hui le code d'action protège la correction de coordonnée ; prévu ensuite, pour les
   tâches très sensibles de l'édition Master (écriture dans un récepteur, mise à jour de
   firmware, correction de coordonnée, changement de caster) : double authentification (TOTP ou
   clé FIDO2/WebAuthn, qui couvre aussi l'empreinte ou le visage via le téléphone ou l'ordinateur
   du propriétaire), et badge RFID sur la station elle-même (lecteur sur le Pi : l'opération n'est
   validée que badge présenté dans la minute). Règle : jamais une seule preuve pour ces tâches ;
   l'interface conviviale garde le code d'action. **Côté hub, fait le 4/11 soir** : double
   authentification TOTP facultative par compte (QR code, codes de secours, secret chiffré), demandée
   à la connexion et en confirmation (5 min) pour les actions très sensibles ; `HUB_MFA=required`
   pour l'imposer ; `hubctl user totp-off` en dernier recours. **Côté station, fait le 4/11
   soir** : `--enable-action-totp` (QR code dans le terminal, premier code exigé, secret
   `secrets/action-totp` 0600, jamais journalisé) ; le code fixe ne vaut plus, chaque code TOTP
   ne sert qu'une fois, même verrou (5 erreurs → 30 s) ; l'interface (Station et Master) demande
   alors « code à 6 chiffres » ; `--disable-action-totp` pour revenir au code fixe. Reste :
   WebAuthn quand l'interface de la Station passera en HTTPS, et la même confirmation pour les
   écritures dans un récepteur lancées depuis l'interface quand elles existeront (aujourd'hui :
   ligne de commande seulement, ou ordre du hub confirmé en 2FA). **Badge RFID : option
   facultative, mise de côté** (décision du propriétaire le 5/11, 4 h 18 : « un peu trop
   extrême » pour le moment) ; la double authentification TOTP suffit. À reprendre seulement sur
   demande.
10. **Sauvegarde automatique** (demande du 4/11, 17 h 52), côté station et côté hub, locale et
    vers un serveur distant (cloud) : station — `station.toml`, `secrets/`, `corrections.jsonl`,
    `hub-events.json`, `bin/history/` dans une archive chiffrée (age ou GPG), copie locale (clé
    USB ou second support) et envoi vers un dépôt distant (S3, SFTP, rclone) sur un rythme réglé ;
    hub — `.env`, `data/tls`, `data/updates/signing.key`, `data/wireguard`, sauvegarde PostgreSQL
    (`pg_dump`) et `data/decipede`, même mécanique, avec vérification de restauration périodique.
    Les secrets ne quittent jamais la machine en clair ; la clé de chiffrement est remise au
    propriétaire hors ligne. **Fait le 4/11 soir** : station — `[backup]` (dir, remote rclone
    « nom:chemin » sans identifiant, recipients age, every_h, keep), archive `tar.gz` chiffrée
    par age (crate `age`, clé privée jamais sur la station), manifeste SHA-256, rotation locale et
    distante, état dans `/api/status` et les deux interfaces, `--backup-now`, `--backup-keygen`,
    `--list-backup`, `--restore-backup` (dossier neuf, vérifié) ; hub — minuteur hôte
    `rtkc-hub-backup.timer` (03:15) et `deploy/host/rtkc-hub-backup.sh` (age et rclone
    de l'hôte, `data/backup/recipients.txt` et `backup.conf`), état remonté par l'agent hôte et
    conseil dans l'onglet Serveur (non configurée, échec, plus de 48 h). Reste : vérification de
    restauration périodique côté hub (elle demande la clé privée : à faire par le propriétaire,
    procédure dans `docs/exploitation.md`).
11. **Bases Centipède et RTKBase sans retouche du récepteur** (demandes du 5/11, 4 h 22 à
    4 h 46 : « l'utilisateur de Centipède ne va pas aller dans le SSH », « si on ne propose pas le
    F9P on laisse de côté plein de bases existantes »). Fait le 5/11 : la Station lit l'UBX brut
    d'un u-blox (RXM-RAWX, RXM-SFRBX, réglage RTKBase des F9P) et le convertit en RTCM 3 (MSM7
    GPS/GLONASS/Galileo/BeiDou, éphémérides 1019/1020/1042/1046 ; Galileo vérifié par CRC, les
    autres après deux décodages identiques), seulement si le flux n'a pas déjà ses observations ou
    éphémérides RTCM ; l'assistant reconnaît « UBX brut » ; doublure `gnss-sim f9p` ;
    installateur avec la question 1 Station / 2 Master ; manuel : Station ou Master, installation
    pas à pas par SSH. **Vérifié sur données réelles** (5/11) : enregistrements publics d'un ZED-F9P
    (tests de pygnssutils, BSD-3, environ 28 min, 1 677 époques, 55 037 SFRBX) : tous les signaux
    reconnus (GPS L1C/A L2C, Galileo E1 E5b, GLONASS L1 L2, BeiDou B1I B2I, SBAS), MSM7 relu à
    0,3 mm près, éphémérides des quatre constellations décodées, position autonome avec ces
    éphémérides à 2–7 m de résidus RMS par constellation (diagnostic :
    `UBX_FILE=… cargo test -p gnss-engine --lib capture -- --ignored --nocapture`).
    **Septentrio en SBF (5/11, demande « la Station doit lire le SBF directement »)** :
    `gnss-engine/src/sbf.rs` — MeasEpoch (sous-blocs de types 1 et 2) → MSM7, GPSRawCA,
    GALRawINAV (CRC 24 bits et indicateur du récepteur), GLORawCA, BDSRaw → éphémérides par le
    décodeur commun `NavDecoder` (extrait de l'UBX), PVTGeodetic → position proposée par
    l'assistant ; entrées de la Station (« SBF brut »), import RTKBase (formats `ubx` et `sbf`
    repris sans blocage, signalés), doublure `gnss-sim mosaic`, bloc d'essai SBF0. **Vérifié sur
    l'enregistrement de la station d'essai** (mosaic-X5, firmware 4.15.1, 39 min, 2 368 époques, 71 260 trames de
    navigation, aucune erreur de CRC) : 21 signaux reconnus, MSM7 relu à 0,3 mm, éphémérides GPS
    13, Galileo 40, GLONASS 20, BeiDou 15, position autonome à 4–9 m de résidus RMS par
    constellation ; rejeu par la Station : 1 347 messages RTCM relus sans erreur par un décodeur
    indépendant (pyrtcm). Corrigé au passage dans l'encodeur MSM7 (tous récepteurs) : découpage à
    64 cellules compté en satellites × signaux (six signaux BeiDou débordaient), et un signal sans
    numéro MSM (GLONASS L3) ne fait plus refuser tout le message GLONASS. Diagnostic :
    `SBF_FILE=… cargo test -p gnss-engine --lib sbf::capture -- --ignored --nocapture`.
    **Utilisateur du récepteur (firmware ≥ 4.15)** : `secrets/septentrio-login` (0600), envoyé
    (`login`) avant les commandes du profil et de la mise à jour, masqué partout ; repris par
    l'import de RTKBase depuis la ligne `login` de `receiver_cfg/Septentrio_Mosaic-X5_4.15.cfg`
    (RTKBase crée l'utilisateur ainsi ; `settings.conf` n'en contient pas), ou
    `--septentrio-login` ; doublures de profil et de firmware qui exigent la connexion. Reste
    aussi : **migration de la station d'essai préparée** (5/11, `docs/station/migration-54.md`) : répétition
    générale de `install.sh --replace-rtkbase` sur un fausse station d'essai réussie
    (`deploy/station/repetition-reprise-rtkbase.sh`) ; la 1230 émise par RTKBase est reprise
    (`glonass_biases`) ; éphémérides UBX datées par l'horloge du système sans RXM-RAWX. Reste
    aussi : (a) un
    essai sur un F9P du propriétaire (le sien, trop ancien, faisait planter u-center) ; (b) **fait
    le 5/11** : étape « Configurer mon récepteur » dans l'assistant web (`/api/setup/receiver/…`) :
    profil `ublox_brut` (F9P neuf en sortie brute comme RTKBase : RXM-RAWX, RXM-SFRBX, NAV-PVT,
    modèle stationnaire, UBX permis sur le port ; clés de la table publique F9P, à confirmer au
    premier envoi), profils existants pour X20P, UM980, mosaic ; aperçu (commandes, VALGET u-blox),
    case de confirmation, envoi accusé, vérification par RXM-RAWX en brut, sauvegarde des valeurs
    d'avant et retour arrière u-blox ; utilisateur Septentrio 4.15 ; position NAV-PVT pour la
    moyenne de l'assistant ; débit d'un UART u-blox monté à 115 200 bauds en dernier (F9P d'usine à
    38 400), port rouvert à ce débit pour la vérification, débit laissé au retour arrière ; (c) image pour carte SD (Raspberry Pi OS Lite, les deux éditions, choix 1/2 dans l'assistant,
    `http://rtkc.local:8080`, code de l'assistant choisi sur la carte) ; (d) BeiDou GEO (D2)
    non décodé (invisible de France) ; (e) lieu de publication des versions et de l'image : au
    choix du concepteur d'origine (son compte, dépôt « Station de RTK Community », fork, ou Station
    intégrée à une autre version du hub).

## Questions ouvertes (au propriétaire)

- Les noms : « Station de RTK Community » et « Station de RTK Community Master » conviennent-ils ?
- Le matériel visé en premier : Raspberry Pi 4/5 ? Pi Zero 2 W pour l'édition conviviale ?
- L'ordre des récepteurs : UM980 et X20P d'abord, comme sur le banc ?
- L'édition conviviale doit-elle fonctionner sans le hub, avec n'importe quel caster ? Le plan le
  suppose (et de même pour le rover).
- Rover : réponse du 2/11 — tout téléphone, y compris Huawei ; libre ; USB, série, Bluetooth
  classique et basse consommation ; compatible SW Maps, QGIS, etc. Matériel : rover fait maison,
  esprit Centipède (ZED-F9P, HC-05/HC-06 ou ESP32, USB OTG). Reste : quel montage précis essayer
  en premier, après le 6/11.

## Fait le 2/11 (socle, jalon 1)

- `crates/station-core` : configuration `station.toml` validée par édition, entrées série
  (lecture seule), TCP, fichier et relais NTRIP ; tramage ; position et matériel déclarés
  (réécriture des 1005/1006/1033, injection quand le récepteur ne les émet pas, seulement pendant
  les observations) ; identifiant de station ; filtre ; source NTRIP selon le document 7 ;
  serveur TCP et fichiers horaires (Master) ; entrées de secours (Master) ; API locale
  (`/api/status`, `/api/config` sans secret ni coordonnée, `/health`) ; deux interfaces.
- `crates/station` : binaires `rtkc-station` et `rtkc-station-master`, `--check`.
- 16 essais unitaires ; essai à blanc : rejeu du simulateur → Master → serveur TCP (position
  réécrite et injectée, 1033 déclarée), refus de la même configuration par l'édition Station.

## Fait le 2/11 après-midi (jalon 2, partie hub)

- `scripts/station-essai.sh` : essai local complet, **18/18** (relais, position et identifiant
  réécrits, document 7 : 409, mot de passe refusé, point inconnu, coupure et reprise du caster ;
  Master : secours, serveur TCP, console ; refus des fonctions Master par l'édition conviviale).
- Client du hub : **événements** du document 11 en lecture longue, curseur gardé avec l'instance
  du hub (`hub-events.json`), resynchronisation explicite sur 410, 409 ou nouvelle instance ;
  **rapports d'erreur** du document 15 (avertissements et erreurs du cœur, expurgés, une fois par
  heure et par empreinte, 30 au plus) ; télémétrie rapportée au point de montage du jeton.
  Réglages `[hub] events` et `reports` (activés par défaut).
- Interfaces : section « Ce que le Hub de RTK Community dit de votre base » (édition conviviale : état
  pour le caster, santé, contrôle de position, conseils sur le flux, messages du hub) ; panneau
  Hub de RTK Community dans la console Master (lectures, événements, conseils, télémétrie, rapports).
- Essai d'interopérabilité dans `scripts/e2e.sh` : Station Master reliée au hub en HTTPS avec l'AC
  remise.

Jalon 2 terminé : l'assistant de mise en route en trois étapes existe (`ui/setup.html`) ; vue du ciel en carte polaire faite le
7/11, onglet Flux).


## Fait le 5/11 (lot S1 de l'audit RTKBase : réglages depuis la page)

Constat du propriétaire après la bascule de la station d'essai : rien ne se règle depuis la page, contrairement
à RTKBase. Audit point par point dans `audit-rtkbase.md` (lots S1 à S4 ; décision : deux éditions
gardées, Station = RTKBase en mieux, Master = secours, serveur TCP, fichiers, vue détaillée).

- `station-core::settings` : opérations `caster_set`, `caster_remove`, `receiver_add`,
  `receiver_remove`, `station_name` appliquées au document TOML en gardant les commentaires
  (toml_edit), configuration vérifiée avant écriture, copie `station.toml.avant-reglage-<date>`,
  mot de passe dans `secrets/caster-<chaîne>-<hôte>-<point>` (0600, jamais dans le fichier, le
  journal ni une réponse), journal `reglages.jsonl` ; `GET /api/settings` (vue sans secret, ports
  série libres, journal), `POST /api/settings/apply` (code d'action ou TOTP, un changement par
  relance, code 76).
- Page : section « Réglages » commune (`ui/settings.js`) dans Station et Master : casters
  (ajouter, modifier, retirer), récepteurs (ajouter depuis un port détecté ou TCP, retirer),
  renommer, derniers changements ; anglais.
- 6 essais unitaires, bloc e2e (vue sans secret, 403, 422 sans relance, 202 avec relance 76),
  manuel FR/EN, installation.

Suite (S2) : suspendre/reprendre une chaîne ou un caster, « Configurer mon récepteur » et
position en service, caster NTRIP local, carte sur la page d'état.

## Fait le 5/11 soir (S3, partie 1 : RINEX natif, échanges avec le hub)

Demande du propriétaire (16 h 45) : « RINEX 3 et 4.02 natif, NTRIP v1/v2, TLS, la communication
avec le hub je veux tout voir, à la pointe ».

- `station-core::rinex` : sortie `kind = "rinex"` (3.04 ou 4.02, horaire ou quotidien, pas,
  gzip, marqueur IGS, purge) écrite par la station depuis son flux (`gnss-engine::stream::Feeder`
  → `products::write_rinex_obs` / `write_rinex_nav_version`) ; fichier de la période en cours
  réécrit toutes les 60 s ; en-tête `mp-station <version>` / `Station de RTK Community` (champs
  `program`/`agency` ajoutés à `RinexObsHeader`). Permis dans l'édition Station comme les fichiers
  RTCM (les casters seuls comptent pour la limite de trois). Réglages : « Ajouter un
  enregistrement » (RINEX ou RTCM brut), modifier, retirer ; op `recording_set`.
- Échanges avec le hub : journal en mémoire (400) de chaque requête et réponse du client du hub
  (`hub::EXCHANGES`, corps ≤ 4 ko, jamais le jeton), `GET /api/hub/exchanges`, volet
  `ui/hubx.js` dans les deux pages, export JSON.
- Essais : unitaires (RINEX 4.02 et 3.04 relus, gzip ; enregistrement depuis la page), e2e
  (UBX0 écrit un RINEX 4.02 relu par georinex, navigation `> EPH` ; journal des échanges de la
  Master en HTTPS sans jeton). Manuel FR/EN.

## Fait le 5/11 soir (S2 bis : surveillance de la machine et des flux)

Demande du propriétaire (18 h 21) : « gestion multi-récepteur, monitoring hardware
micro-ordinateur, monitoring des flux, mise à jour firmware, système, rien ne doit manquer ».

- `station-core::monitor` : relevé toutes les 10 s, 24 h en mémoire (8 640 points) ; machine
  (`/proc/stat`, `loadavg`, `meminfo`, `net/dev`, zones thermiques, `cpufreq`, `statvfs`,
  `get_throttled` du firmware du Pi et `rpi_volt`, `adjtimex`, `VmRSS`) ; flux par chaîne
  (débits, âge, CRC, satellites, latence, sorties par nature) ; alertes avec hystérésis et journal
  (200 changements) ; `GET /api/monitor`, `GET /api/monitor/history` (colonnes réduites).
- Page : `ui/monitor.js` dans les deux éditions : alertes (icône + libellé), tuiles avec courbe
  (une échelle par graphique, réticule et infobulle, min/max en clair), envoi vers les casters
  (palette validée bleu/orange/aqua, étiquettes directes), tableau des sorties, journal des
  alertes ; anglais.
- Compteur de satellites d'un MSM découpé (BeiDou à 64 cellules) : les morceaux d'une même
  époque sont additionnés (l'en-tête Master ne comptait que le dernier).
- Essais : unitaires (lecture de `/proc`, relevé réel, alertes et hystérésis, historique réduit,
  MSM découpé), e2e (surveillance de UBX0).

## Fait le 5/11 soir (S2 : maintenance du récepteur en service, RINEX 3.05)

- `lib.rs` : `InputCtl` (registre des entrées, `pause`/`resume` : la tâche est abandonnée, le port
  refermé, la chaîne et les autres continuent ; état d'entrée `maintenance`).
- `maintenance.rs` : ouverture par le code d'action (`POST /api/maintenance/open`), jeton propre à
  la maintenance (10 caractères), port imposé (`setup::Maintenance` : routes de l'assistant —
  écoute, aperçu, envoi, retour arrière, moyenne — fusionnées dans la station, `X-Setup-Code` =
  jeton, autre port refusé), prolongation, fermeture, fermeture d'office après 20 min jamais pendant
  une opération ; firmware depuis la page (`POST /api/maintenance/firmware`, `.suf`/`.pkg`, 96 Mo
  au plus, `receiver_job::flash_local`, journal du firmware « order: page »).
- Réglages : `position_set` (llh arrondi, ecef retiré, hauteur d'antenne ; coordonnée jamais dans
  le journal), `input_baud`.
- Surveillance : chaîne en maintenance signalée comme telle (pas « récepteur muet »).
- RINEX 3.05 ajouté (demande du propriétaire, 19 h 01) : 4.02 (défaut), 3.05, 3.04.
- Page : `ui/receiver.js` (quatre volets, anglais) ; manuel FR/EN ; e2e « maintenance du
  récepteur » sur doublure u-blox.

## Fait le 5/11 soir (S3, partie 2 : page Système)

- `station-core::system` : couche `tracing` (2 000 événements, codes `XXXXX-XXXXX` masqués),
  `GET /api/system` (version, OS, superviseur, A/B, mises à jour par le hub, maintenance),
  `GET /api/system/logs` (niveau, texte), `GET /api/system/logs.txt`, `POST /api/system/restart`
  (code 76), `POST /api/system/power` (`reboot`/`poweroff` déposés dans `<STATION_BASE_DIR>/power`).
- `install.sh` : service système `rtkc-station-power.path` + `.service` + script
  `/usr/local/libexec/rtkc/station-power.sh` (n'accepte que reboot/poweroff, efface la demande
  avant d'agir) ; la station garde `NoNewPrivileges` ; désinstallation complète.
- `ui/system.js` dans les deux pages (anglais) ; manuel FR/EN ; e2e (journal sans code ni jeton,
  actions gardées, machine refusée sans service système).

## Fait le 5/11 soir (S3, partie 3 : archive des enregistrements)

- `station-core::records` : liste par sortie et par jour, chemin `AAAAMMJJ[/fichier]` vérifié
  (alphabet, pas de `..`, résolution sous le dossier de la sortie, liens vers l'extérieur
  refusés) ; `GET /api/records`, `GET /api/records/file`, `POST /api/records/delete` (code).
- `ui/records.js` dans les deux pages ; manuel FR/EN ; e2e sur UBX0 (téléchargement relu, chemins
  hors dossier refusés, suppression gardée par le code).

## Fait le 5/11 soir (sorties locales dans les deux éditions, double authentification depuis la page)

Décision du propriétaire (20 h 54) : « oui caster local aussi, tcp, série ».

- `station-core::localcaster` : caster NTRIP local (v1 `ICY 200 OK` brut, v2 `HTTP/1.1` découpé,
  table des sources avec position au dixième de degré, Basic facultatif, clients bornés, GGA
  ignoré) ; sortie `serial` (RTCM sur un port série, réouverture toutes les 5 s) ; serveur TCP,
  caster local, port série et enregistrements permis dans l'édition Station (Master garde les
  entrées de secours et les casters au-delà de trois) ; port d'écoute unique (sorties locales et
  interface) ; RINEX : validation de la version, du pas et du marqueur ajoutée à `validate`.
- Réglages : « Ajouter une sortie locale » (`local_set`, mot de passe du caster local dans
  `secrets/local-<chaîne>-<point>`) ; Surveillance : sorties locales dans le graphique d'envoi.
- Reprise de RTKBase : serveur RTCM, caster local (port, point, utilisateur, mot de passe à part)
  et enregistrement repris dans les deux éditions.
- Système : double authentification activée et retirée depuis la page (QR code SVG fait par la
  station, secret en attente 10 min, premier code exigé).
- Manuel FR/EN (« Station ou Master » réécrit) ; essais unitaires (caster local de bout en bout
  v1/v2/401/503, sorties locales depuis la page, reprise RTKBase) ; e2e (TOTP depuis la page).

## Fait les 5 et 6/11 (audit concurrence ; agents internes en corrélation avec le hub)

Demandes du propriétaire : « fais un audit de Station vis-à-vis de la concurrence, corrige et
améliore » (5/11, 21 h 34, redite le 6/11 à 5 h 24) ; « IA interne avec plusieurs agents pour le
contrôle et le suivi sans avoir recours à une IA externe payante, en corrélation avec le hub »
(6/11, 5 h 26). Audit : `docs/station/audit-concurrence.md`.

- `station-core::notify` : alertes envoyées (ntfy, webhook JSON, Telegram ; jetons dans
  `secrets/notify-*`, URL avec identifiants refusée), niveau minimal, silence par alerte,
  résolutions, essai depuis la page, journal `notifications.jsonl` ; branché sur la surveillance,
  les agents, les redémarrages et extinctions demandés depuis la page.
- `station-core::uiauth` : connexion facultative à l'interface (`[api] user`, PBKDF2-SHA256 dans
  `secrets/ui-password`), HTTP Basic partout sauf `/health`, verrou après 10 échecs par minute.
- Chien de garde systemd (`WatchdogSec=120`, `NotifyAccess=main`, `READY=1`, `WATCHDOG=1` et
  `STATUS=` à chaque pas de surveillance, sans dépendance).
- Réglages : alertes envoyées, connexion, copies de `station.toml` (retour à une copie vérifiée,
  copies uniques même dans la même seconde), filtres par caster (`drop_types`, `keep_types`),
  envoi RINEX (`push`, rclone, journal `push.jsonl`).
- Surveillance : écart de la position fixe du récepteur à la position déclarée (> 0,30 m).
- `station-core::agents` : six agents (Signal avec ciel appris par créneau de jour sidéral,
  Flux, Matériel avec prévisions de température et de disque, Position, Enregistrements,
  Coordinateur), hystérésis, apprentissage gardé dans `agents.json`, `GET /api/agents`, section
  « Les agents de la station » dans les deux pages (anglais).
- Hub : `fleet` (agent réseau : modes communs entre bases à partir des verdicts de `watch` et des
  diagnostics des stations), `status.features`, champ `agents` de la télémétrie vérifié,
  `GET /station/fleet-context`, `GET /api/v1/fleet/agents`, alertes `fleet:*`, résumé des comptes
  IA ; `watch` ne prend plus d'action automatique sur un verdict en mode commun. Bloc « Agents
  internes » dans l'onglet Agents IA. Contrat : document 19, OpenAPI.
- Essais unitaires (agents : 13, alertes : 4, connexion : 2, réglages, envoi RINEX, agent réseau :
  3) ; e2e : alertes reçues par une doublure ntfy/webhook, chien de garde sur un socket de
  notification, connexion et verrou, retour à une copie, caster qui refuse diagnostiqué ;
  station Master reliée au hub en HTTPS : fonctions annoncées, contexte lu, diagnostics vus des
  opérateurs.

- Page en onglets (6/11, 7 h 23, « il n'y a pas d'onglet ? ») : `ui/tabs.js` dans les deux
  éditions — État, Agents, Surveillance, Hub (avec liaison seulement), Réglages,
  Enregistrements, Récepteur, Système ; pastilles des diagnostics et des alertes, onglet gardé
  dans l'adresse et au rechargement, flèches du clavier.

- Brancher et débrancher (6/11, 7 h 59, « ça devrait être plug and play ») : entrée `absent`
  neutre (ni alerte, ni voyant rouge, ni diagnostic ; reprise dès le retour), `hotplug.rs`
  (écoute passive des nouveaux ports `/dev/serial/by-id`, ajout de la chaîne si observations
  GNSS, un seul ajout par appareil USB, « à configurer » sinon), agents : décrochages comptés sur
  les vraies coupures, nom de la chaîne en tête du diagnostic.

Reste : carte (décision du propriétaire), contrôle autonome de position par PPP
(SNMP fait le 7/11) ; IA locale facultative (modèle libre sur le réseau local) pour expliquer en
langage courant, si le propriétaire le souhaite.

## Fait le 6/11 (Flux façon Spider/Pivot, plusieurs récepteurs, antenne, hub, mises à jour)

- Page unique pour Station et Master (`master.html` retiré), onglet **Flux** (`fluxhist.rs`,
  `ui/flux.js`) : graphiques 1 h / 6 h / 24 h, C/N0 selon l'élévation, entrées, sorties, messages,
  **rapport de qualité** (`/api/flux/report`).
- Plusieurs récepteurs : entrée `kind = "chain"` (secours par le récepteur d'une autre chaîne,
  registre des trames brutes `raw_tx`, 1005 de l'autre chaîne si autre antenne),
  `[pipeline.complete]` (`complete.rs` : constellations manquantes prises à la même époque, MMB et
  identifiant de station), modèles (`Change::Model` : `ssr`, `temps_reel`, `secours`,
  `complement`, `rinex`), point de montage expérimental, déplacement d'une sortie, tableau « qui
  alimente quoi ». Station : 2 récepteurs ; Master : 4.
- Réglages : antenne (`antenna_set`), présentation par caster, groupe d'antenne, liaison au hub
  (`hub_set`, `hub_remove`).
- Mise à jour depuis la page (`manualupd.rs`, `/api/update/upload`, confirmation sans hub).
- Interface web du récepteur (`webrelay.rs`, port 8091, adresse du demandeur seulement, 30 min).
- Contrôle de position par la station (`pilier.rs`, `[pipeline.monitor]`, `/api/pilier`) : ligne
  de base RTK chaque seconde depuis une base voisine (NTRIP, `neighbor_add`) ou un second récepteur,
  mouvement brusque et écart durable en alertes de la surveillance.
- Qualité du signal par chaîne (`sigqual.rs`, `gnss_engine::sigqc`) : multitrajet par bande, sauts
  de cycle, complétude, seuils IGS, fenêtres de 15 min, dans le rapport de qualité.
- Audits : `audit-multi-recepteurs.md`, `audit-spider-pivot.md` ; fiche
  `docs/base-ssr/modeles-multi-recepteurs.md` ; plans `docs/base-ssr/plans/`.

- S1, contrôle du binaire manuel : sortie version bornée à 1 024 octets, code de
  sortie et UTF-8 vérifiés ; tests locaux avec exécutables factices. Politique de
  signature manuelle toujours à résoudre avant qualification du chemin complet.

- S1 : extraction des mises à jour bornée, y compris les membres ignorés ; rejet
  des doublons et membres non ordinaires, vérification de la fin gzip et du CRC.

- S2 partiel : solveur spp isolé, GPS/Galileo à deux fréquences, horloges séparées,
  refus de rang incomplet, dédoublonnage satellites, résidus et rejet borné. Intégration
  Sky/fenêtre médiane/agents/interface, validation réelle et coût matériel restent ouverts.

- S2 : fenêtre médiane bornée et testée séparément, seuils stricts et fraîcheur ;
  le branchement au solveur devra aussi refuser les époques GNSS répétées/périmées
  et réinitialiser la fenêtre lors d'un changement d'entrée ou de référence.

- S2 raccordement PC : Sky, état, Flux et agent position.autonomous_offset ; admission
  fraîche/unique, fenêtre vidée à la bascule, traductions FR/EN. Qualification réelle,
  intégration RTCM de bout en bout et coût du solveur dans la boucle restent à mesurer.

- S2 validation locale : 60 époques synthétiques encodées en RTCM puis décodées par
  Feeder ; position vraie sans avertissement, déclaration +20 m Est avec avertissement.
  Il reste à confronter le résultat aux données réelles et à mesurer le coût matériel.

- S3 : banc autonome réel Station/caster C/client Python Rover réussi pour v1, v2,
  fragmentation des échanges Station/caster, reconnexion et refus d'authentification.
  Bloc ajouté à e2e.sh ; campagne globale PostgreSQL/Hub non exécutée. Fragmentation
  vers le client Rover non forcée, performances longues non qualifiées.

- S4 : syntaxe mosaic confirmée par le guide fabricant v4.14.10 ; commandes
  conservées, contrôle USB1 renforcé. Qualification documentaire/locale seulement.

- S1 : noms de version A/B bornés et sans chemin ; création exclusive du binaire
  temporaire. Courses sur les parents et signature manuelle restent ouvertes.

- S5 : fraîcheur des corrections : refus des dates futures et des dépassements
  arithmétiques, seuil existant de dix minutes conservé.

- S5 archives : refus des jours/fichiers symboliques et fichiers spéciaux ;
  un jour ne peut pas résoudre la racine entière. Courses concurrentes ouvertes.

- S2 : douze cas synthétiques couvrent les quatre paires isolées GPS/Galileo ;
  refus monofréquence. Biais inter-signaux réels non qualifiés.

- S5 : garde commune pour réglages/conseils/corrections/mise à jour manuelle ;
  libération automatique sur refus ou annulation, maintien après écriture.

- S5 client Hub : budget local JSON 4 Mio appliqué avant accumulation ; corps
  tronqué/JSON invalide refusés. Aucun changement du serveur Hub.

- S5 contrat 11 : validation des séquences contiguës, bornes et next_after avant
  persistance du curseur. Tests négatifs locaux, pas qualification serveur distant.

- S5 : erreurs 409/410 validées avant recul du curseur, aucune soustraction
  sur borne négative ou absente ; persistance après crash toujours ouverte.

S5: bounded local event cursor loading, Linux no-follow/nonblocking open, identity and nonnegative sequence checks. Invalid data replays from zero. Parent-directory races and durable saving remain outside this check.


S5: persist event cursor before in-memory advancement; exclusive private temporary file, fsync, atomic rename and Linux directory sync. Failure holds progress. Local obstruction/recovery test; power-cut and parent-directory races not qualified.


S1: manual uploads require a pre-pinned station.update_signing_key and signed contract-17 manifest before writing/executing candidate bytes. Local upload header/UI extension, no Hub edits. Release producer must deliver signed manifest. Parent directory races and physical rollback remain separate.


S1: launcher arithmetic injection reproduced locally via attempts; fixed with bounded decimal validation before arithmetic. Nineteen local cases PASS. No privilege escalation claimed, no actual service or receiver invoked.


S1: bounded launcher metadata snapshots, special files and symlinks refused, atomic digest replacement. Twenty-seven numeric/metadata cases PASS. Full JSON parsing, parent-directory races, power-cut rollback remain unqualified.

S5: validate explicit reference-change acknowledgement before local coordinate rewrite; require reference generation and exact three-value suggestion. Station-only change, based on supplied Hub response. Durable mutation recovery remains open.


S5: correction checks observation UTC and bounded TTL independently of fetch time; future/missing/expired timestamps refused. Declared freshness only, no accuracy claim.

S5 UI: all-suspended/empty station no longer healthy; future/overflow frame ages rejected. Neutral healthy wording does not claim remote delivery or declared position. Local health boundary tests and bilingual manual update validation.

S5: durable reference-change intent before HTTP, private Linux journal and per-chain file lock. Lost ACKs are reconciled by read-only operation lookup after explicit owner confirmation, never another POST. Context/age/config checks and newer-reference requirement prevent duplicate offsets. Three journal SIGKILL phases and real Station lost-ACK/SIGKILL/reconfirmation loopback bench; simulated Hub only.

S5: common config_file snapshot/commit for settings, advice and correction; Linux directory anchoring, no-follow/nonblocking bounded reads, private exclusive temporaries/backups, file locking and fsync. Correction retains its snapshot across the Hub call. Four focused cases, existing settings/API/rewrite regression tests; external-editor race after final comparison and multi-file secret/config transaction remain open.

S1: restart and UI update metadata share a 64 KiB, object-only, no-follow/nonblocking reader; executable SHA is streamed in 64 KiB chunks. Three focused tests cover exact bounds, malformed values, links/FIFO and digest boundaries. Ancestor-directory races and metadata authenticity remain outside this change.

S1: firmware jobs/results use bounded metadata reads; firmware reads are regular/no-follow/nonblocking, exact-size and at most 128 MiB. Cleanup accepts only the task-specific filename. Exclusive private downloads and unique synced JSON temporaries; incomplete running markers block another job. Four receiver-job tests pass with a local TCP simulator and no physical receiver. Parent-directory races and authorization revalidation at restart remain open.

S1 firmware restart: retain signed manifest/signature and source Hub URL; revalidate against current explicit pinned key, owner permission, pipeline/target/baud and window before opening the receiver. No new Hub API. Compatibility: unsigned historical job records and runtime-only /meta keys are refused. Local simulator positive path and 14 authorization-change negatives; remote order cancellation, signed order envelope, producer serialization and physical firmware remain unqualified.

S1 firmware queue: private nonblocking file lock shared by queue publication and startup execution; competing producers cannot overwrite job/running markers. Directory fsync required after job-to-running rename before receiver access. Two concurrent local producer threads and hostile lock file tests added. Power cuts and uncooperative ancestor-directory/lock replacement remain unqualified.

S1 version store: Linux descriptor-anchored directories, no-follow base/bin/version/fallback paths, immutable version directories and exclusive executable writes; private update lock, pending update exclusion, unique link/marker temporaries. Directory links/reuse/anchor/lock tests and real signed harmless ELF install PASS. No power-cut qualification; launcher does not participate in the apply lock, hostile hierarchy changes remain outside the guarantee.

S2/S5 source continuity: carry direct-input connection generation on queued frames, reset Sky context on same-port reconnect, reset held completion epochs on receiver change, and reset file replay readers per pass. Queued old/new frames and split-tail test, SPP median/nav reset, completion reset and supplement regressions. Upstream identity propagation through followed chains and secondary complement streams remains open.

S5: Hub origin now parsed with reqwest's URL parser; credentials, paths, query/fragment and ambiguous separators refuse. Regression reproduced the old acceptance of http://[::1]@example.invalid without network access. JSON and binary resource paths are resolved against the verified origin and may not change it. No-connection negative tests plus existing Hub client tests; no real endpoint contacted.

S1 transport: signed size still bounded by independent 128 MiB local limit; bounded response reads for binary transfers, Content-Range validation, five-response download budget including incomplete HTTP successes, no upfront size-controlled allocation. Nine binary HTTP cases, exact resume, five-short-success termination and zero-request oversized tests on loopback only. Existing per-request timeout/backoff retained.

S5 SNMP : premier sous-identifiant OID calculé en u64 (deux arcs combinés), puis limites distinctes à la lecture. Débordement original reproduit ; grands arcs et requêtes aller-retour testés. Aucun changement d'écoute, communauté ou récepteur.

S5 TOTP : activation limitée à cinq erreurs et dix minutes monotones ; secret consommé sous verrou, aucune réinsertion concurrente ; démarrage, confirmation et retrait partagent WritePermit. Interface FR/EN efface la clé périmée/épuisée. Tests de budget, expiration, usage unique et refus pendant mutation. Le stockage du secret et les coupures électriques restent à revoir séparément.

S5 stockage authentification : helper config_file partagé, lecture bornée sans liens de fichier/dossier immédiat, publication TOTP exclusive par lien dur d'un temporaire synchronisé. Débordements de taille et forme PBKDF2 refusés. Reproduction du dossier TOTP lié avant correctif ; 6 tests stockage, 9 correction et 3 connexion passent. Suppression TOTP historique et ancêtres supérieurs restent hors de cette tranche.

S5 preuve intégrée TOTP : scripts/station-totp-local.py lance uniquement une Station temporaire, chaîne désactivée, sans Hub/récepteur. Cinq erreurs, sixième refus, nouvelle clé, confirmation HTTP, refus pendant relance, sortie 76 et nouveau processus avec TOTP actif : PASS. Journal privé et secrets détruits avec le dossier temporaire, seuls résultats génériques publiés.

S5 retrait TOTP : helper commun API/CLI, dossier ancré et fsync après unlink, liens et fichiers spéciaux refusés. Tests sur dossier lié, lien de fichier, FIFO, suppression normale et répétée. Les ancêtres supérieurs et une modification hostile non coopérative restent hors de la preuve.

S5 enregistrements : lecture progressive HTTP au lieu de fs::read intégral, longueur initiale, quatre corps simultanés, ouverture finale sans lien/FIFO. tokio-util déjà verrouillé devient dépendance directe pour ReaderStream. Trois tests module et vrai processus HTTP : identité sur 2 Mio, quatre fichiers creux de 512 Mio, cinquième 429, état réactif, hausse RSS <64 Mio et libération après abandon. QC RINEX/décompression et courses de dossiers restent séparés.

S1 lanceur : écrasement par rollback.json lié reproduit puis corrigé ; publication privée des comptes rendus, lien de sélection temporaire unique, refus statique des dossiers liés et cibles de version hors nom simple. Lecture finale dd nofollow/nonblock. 37 cas shell jetables PASS, dont retour réel au petit exécutable précédent. Le parseur JSON minimal, les ancêtres remplacés en course, le verrou partagé avec apply et la durabilité restent ouverts : S1 partiel.


Fait le 7 novembre : publications et stockage bornés, historique explicite FR/EN, confirmations archivées sous verrou Rust. Voir compléments des manuels. S1 reste partiel pour le lanceur concurrent et les coupures électriques.

Fait le 7 novembre, S2 : admission MSM mono-identifiant dans le consommateur Station, suspension jusqu’au prochain contexte de connexion en cas de mélange ; essai RTCM synthétique, témoin position autonome conservé. Moteur partagé inchangé.

Fait le 7 novembre, S5 notifications : lecture des secrets via helper commun borné à 4096 octets, sans suivi de liens sous Linux. Sept tests passent, dont témoins lien/fifo/dépassement et serveurs uniquement locaux.


0087 — S5 notifications : journal limité à 8 Mio / 16 Kio par entrée, ouverture commune sans liens sous Linux, erreurs visibles séparément des livraisons. Banc local limites/liens/FIFO ; aucun renvoi causé par une erreur du journal.


0088 — S1 : collision historique du lanceur reproduite puis corrigée par réservation exclusive ; banc Python et scénarios shell PASS. Ancrage complet et verrou commun avec Rust restent ouverts.


0089 — S3 : vrai client Station et Hub/PostgreSQL locaux sans GNSS. Famine des générations reproduite sur88 puis corrigée ; lecture générations après31,755s, recul30s préservé. 17 tests Hub PASS. Pas de TLS/VPN, statut positif/QC, caster/Rover ou matériel qualifiés.


0090 — S5 rapports : défaut Basic séparé par CRLF/tabulation reproduit ; blancs normalisés et URL avec userinfo masquées. Régression locale à secrets fictifs, aucun rapport externe envoyé.


### Revue 8 novembre — T3, T5, T9
FR : les mises à jour automatiques exigent désormais une clé publique explicitement épinglée dans la configuration ; aucune clé issue de /meta ne devient une autorité. Les réponses Hub en erreur sont expurgées avant stockage et journalisation, y compris les champs suffixés token/password/secret. Les réponses réussies restent intactes. Identifiant de mise à jour strictement positif et délai de confirmation de 1 à 999999999 secondes, vérifiés avant téléchargement. Rotation de clé non activée.
EN: automatic updates require an explicitly configured trust anchor; /meta cannot establish trust. Hub error responses are scrubbed before retention or logging, including token/password/secret suffixes. Successful responses are unchanged. Update IDs must be positive; confirmation delays must fit the launcher's 1..999999999 range before download. Key rotation remains disabled.

### Revue — T8
FR : refus des mises à jour automatiques dont la précédence SemVer n'est pas strictement supérieure à la version installée, même signées. Les métadonnées de compilation ne suffisent pas ; versions invalides refusées. Le retour arrière local après échec reste distinct.
EN: signed automatic updates must have strictly higher SemVer precedence. Build metadata alone cannot authorize an upgrade; invalid versions fail closed. Local failure rollback remains separate.

### Revue — T4, T10
FR : un ordre firmware marqué running, ou possédant un résultat local/en historique, ne peut être rejoué. Un rapport définitivement refusé conserve sa preuve sans bloquer tous les ordres suivants. L'archivage reprend après publication du lien uniquement si les deux noms désignent exactement le même fichier inchangé ; un autre fichier, même identique octet par octet, reste refusé.
EN: running firmware orders and orders with pending or archived local results cannot replay. Permanently refused reports retain their evidence without blocking subsequent orders. Interrupted hard-link archival resumes only for the same unchanged inode; equal bytes in another file are insufficient.

### Revue — T7
FR : le lanceur synchronise le fichier temporaire avant publication puis son répertoire ; une erreur de synchronisation interdit le lancement. L'empreinte du binaire installé n'est plus réécrite si elle est identique. Essais locaux avec échec sync injecté ; aucune preuve de coupure électrique matérielle. Coordination complète du verrou avec Rust toujours séparée.
EN: launcher metadata is synced before rename and its parent afterward; sync failure prevents launch. Unchanged installed-binary hashes are not rewritten. Local injected-sync-failure tests only, no physical power-loss qualification. Full shared Rust/launcher locking remains separate.

### Revue — T1, T2
FR : le contrôle du nouveau binaire et la lecture de la configuration utilisent les droits rtkc. Sauvegarde privée exclusive écrite par l'opérateur, sans copie root vers un chemin du service. Création des secrets sous les droits du service ; relevé de migration déplacé dans /var/lib/rtkc-station-rtkbase, root 0700, parents vérifiés, services de retour arrière limités au catalogue. Les anciens relevés du dossier du service ne sont pas importés automatiquement. Essais avec doublures sans root ; pas d'installation matérielle ni qualification complète des autres chemins de migration.
EN: candidate configuration checking and reading use service privileges. Operator backups use exclusive private directories without privileged destination writes. Secret directories are created with service privileges; migration service snapshots move to a root-only directory with checked parents and an allowlist for rollback units. Legacy service-owned snapshots require manual review. Unprivileged fixture tests only; other migration paths are not comprehensively qualified.

### Revue — T6
FR : les reprises bornées sont également effectuées aux échéances de publication pendant le fonctionnement. Une clôture différée par le traitement précédent reste sur disque puis est reprise. Avec push configuré, le tampon fermé n'est supprimé qu'après envoi réussi ; un échec est retenté à la reprise suivante, y compris après redémarrage. Envoi au moins une fois (une coupure après transfert peut entraîner une répétition du copyto), pas exactement une fois. Budgets de reprise inchangés, pas de file de tâches non bornée. La rétention configurée s'applique toujours ; un dépôt indisponible durablement nécessite intervention avant purge. Reprise à partir des éphémérides disponibles dans le tampon, pas reconstitution de navigation absente. Essais GNSS synthétiques et rclone factice, pas de dépôt distant.
EN: bounded recovery now runs during periodic publication. Closed spools survive busy workers and failed transfers, and are removed only after successful delivery. Delivery is at-least-once, not exactly-once; existing recovery and retention budgets still apply. Long outages need operator intervention before retention expiry. Recovery can only reconstruct navigation present in the spool. Synthetic observations and fake rclone only, no remote repository qualification.

### Clés explicites de l'assistant
FR : l'assistant propose une clé publique de publication pour les mises à jour manuelles. Valeur absente : mises à jour manuelles fermées ; aucune récupération réseau. La configuration valide séparément les clés station et Hub (préfixe Ed25519 et 32 octets). Les deux autorités ne sont pas copiées l'une vers l'autre.
EN: setup accepts an optional explicitly supplied manual-release public key. Missing keys keep manual updates closed. Station and Hub anchors are validated independently and never copied between trust domains. No network key discovery.

### Garde natif du lanceur — coordination Linux
FR : le binaire installé entre dans --launcher-guard avant toute lecture de configuration/réseau/récepteur. Il retient le dossier bin et le même verrou privé .update.lock que les mutations Rust, puis exécute le lanceur Bash avec des descripteurs hérités. Bash prépare les métadonnées dans le dossier retenu et ferme le verrou avant exec du service. Station et Master vérifiés avec conflit réel flock, liens/FIFO/permis/hardlink refusés et remplacement du dossier. Le binaire et le lanceur doivent être distribués ensemble ; un ancien binaire sans garde ne constitue pas un repli autorisé. L'image Docker contient déjà les deux composants ; image non reconstruite ici. La protection complète des sous-dossiers mutables et les coupures électriques restent à qualifier.
EN: the installed binary acquires the shared private update lock and retains the bin directory before executing Bash, without loading configuration or opening network/receiver resources. The lock is closed before service exec. Real process contention, unsafe lock files, lock release and renamed-parent anchoring are tested for both editions. Ship the native binary and launcher together; no legacy unguarded fallback. Docker packaging already copies both components but the image was not rebuilt here. Mutable descendant-directory races and physical power loss remain separate qualifications.

### Rotation 17bis — audit hors ligne, non activé
FR : vérificateur de suffixe de chaîne depuis une ancre explicitement fournie, 32 déclarations maximum, champs plats bornés, doubles signatures Ed25519, séquences croissantes, cycles/rejeux/branches refusés, dates futures ou recul temporel refusés. Le changement de hub_instance_id ne remplace pas la preuve cryptographique. Aucune écriture de clé, aucun appel /meta et aucun raccord aux mises à jour. Un préfixe historique ne doit pas être ignoré implicitement. Restent : sélection sûre du suffixe, liaison endpoint, journal atomique/anti-recul, anciennes tâches et reprise crash avant activation.
EN: offline suffix verifier from an explicit local anchor, maximum 32 declarations, bounded flat fields, dual Ed25519 signatures, increasing sequences, cycle/replay/fork and future/backward-time rejection. Hub instance changes are informational, not trust evidence. No key persistence, network fetch or update-path integration. Historical-prefix selection, endpoint binding, durable anti-rollback state and pending-task handling remain prerequisites for activation.

### Journal de rotation hors ligne — préparation sans activation
FR : journal privé lié à l'adresse canonique et à l'ancre initiale, historique complet strictement prolongé, point de contrôle (séquence + empreinte) fourni séparément par l'appelant. Réemploi de Snapshot pour verrou et publication atomique ; fichier privé sans lien dur, document64Kio, chaîne32, dossier128entrées avec réserve temporaire. Deux SIGKILL locaux avant et après commit démontrent ancien/nouvel état complet et libération du verrou. Après commit sans acquittement du point de contrôle, réouverture fermée exigeant réconciliation, jamais adoption automatique. Le point de contrôle indépendant n'est pas encore persisté par Station : cela ne protège pas contre une restauration simultanée du journal ET de son point de contrôle. Aucune configuration, clé active ou tâche firmware modifiée ; crash pendant le renommage/powercut, transaction avec configuration et anciens ordres restent à qualifier.
EN: private offline journal binds canonical endpoint and original anchor, requires exact history extension and a separately supplied sequence/digest checkpoint. Reuses Snapshot locking and atomic publication. Documents, chains and directory entries are bounded. Two real local SIGKILL tests cover pre/post commit, not physical power loss. A committed journal with an unacknowledged checkpoint fails closed pending reconciliation. Station does not yet persist the independent checkpoint; restoring both journal and checkpoint is outside this protection. No active key/configuration/firmware integration.

### Journal de clés : borne avant lecture / Key journal: pre-read bound

FR : la limite de 64 Kio du journal est maintenant appliquée avant lecture et décodage UTF-8, au lieu de la limite générique de configuration de 4 Mio. Le journal reste hors du chemin opérationnel ; transaction configuration/checkpoint et réconciliation restent à qualifier.

EN: the journal 64 KiB limit is now enforced before reading and UTF-8 decoding, instead of the generic 4 MiB configuration limit. The journal remains outside the operational path; configuration/checkpoint transactions and reconciliation still require qualification.

### Lanceur : historique retenu / Launcher: retained history directory

FR : le garde natif ouvre history sans suivre de lien et transmet son descripteur au lanceur. Les publications et synchronisations restent dans ce dossier en cas de remplacement concurrent. Le descripteur historique est fermé avant le service. Le couple binaire/script doit être installé ensemble. Les autres descendants (versions et system), la recette Docker et les coupures matérielles restent à qualifier.

EN: the native guard opens history without following links and passes its descriptor to the launcher. Publishing and syncing remain in that directory after concurrent replacement. The history descriptor closes before the service starts. Install binary and script together. Other descendants (versions and system), Docker execution and physical power cuts remain unqualified.

### Échec du calcul d’empreinte / Hash computation failure

FR : un échec de sha256sum ou une empreinte mal formée interrompt le lanceur avant toute sélection, écriture de marqueur ou archivage. Une sortie ressemblant à une empreinte accompagnée d’un code d’échec est également refusée. La régression reproduisait auparavant un lancement réussi et la perte de la sélection courante.

EN: sha256sum failure or malformed digest aborts the launcher before selection, marker changes or archiving. Even a valid-looking digest with a failure exit status is rejected. The regression previously reproduced a successful launch and loss of the current selection.

### Reprise RINEX équitable / Fair RINEX recovery

FR : les reprises parcourent les périodes dans l’ordre avec un curseur en mémoire, y compris après échec. Un passage retient au plus32 candidats et examine au plus16384 entrées comme auparavant. Après la fin du parcours, le passage suivant repart du début. Essai de65 tampons durablement invalides :32+32+1 tous visités et conservés. Ce test ne prouve pas une livraison distante : il vérifie la progression malgré les échecs. Le curseur est réinitialisé au redémarrage ; les tampons restent persistants. Au-delà du budget d’inventaire, la couverture complète n’est pas garantie et l’état partiel reste signalé. Aucune modification des règles de rétention.

EN: recovery traverses periods in order with an in-memory cursor, including after failure. Each pass retains at most32 candidates and scans at most16384 entries, unchanged limits. After reaching the tail, the next pass starts from the beginning. A65 permanently invalid spool test visits32+32+1 and preserves all inputs. It establishes progress despite failure, not remote delivery. Restart resets the cursor, not persistent spools. Beyond the scan budget, full coverage is not guaranteed and partial inventory remains reported. Retention rules are unchanged.

### Reprise sans observation / Recovery with idle input

FR : tant que la sortie reste ouverte mais sans période courante, le minuteur existant reprend les tampons clos. Même cadence (60s horaire,3600s quotidien), même traitement unique, mêmes budgets. Aucun besoin de nouvelle trame pour déclencher une reprise. Le test explicite attend le vrai minuteur60s, sans émission sur le canal, et vérifie publication et suppression du tampon. Un canal définitivement fermé termine toujours la tâche.

EN: while the output remains open without a current period, the existing timer retries closed spools. Cadence (60s hourly,3600s daily), single-worker coordination and budgets remain unchanged. No new observation is needed to trigger recovery. The explicit test uses the real60s timer, sends no channel frame, and checks publication and spool removal. Closing the channel still terminates the worker.

### Droits de l’importateur / Importer privileges

FR : l’installateur exécute l’import sous le compte rtkc et ne fait plus de chown récursif du dossier de configuration. Si ce compte ne peut pas lire la source, l’import est refusé avant appel : fournir explicitement une copie privée lisible par rtkc. Aucun droit de la source n’est modifié automatiquement. Essais locaux avec doublure de runuser : contrôle du chemin de commande et des refus, pas qualification d’installation root/systemd.

EN: the installer imports as rtkc and no longer recursively chowns the configuration directory. A source unreadable by that account is rejected before invoking the importer: explicitly supply a private copy readable by rtkc. Source permissions are never changed automatically. Local runuser-double tests verify command routing and refusal, not a root/systemd installation.

### Lecture bornée des sources d’import / Bounded import source reads

FR : l’importeur lit désormais settings.conf et les profils auxiliaires comme des fichiers ordinaires, sans suivre les liens sous Linux, avec la borne de configuration4Mio. Un FIFO ne bloque plus la commande. La recherche auxiliaire est bornée à128 entrées ; si dépassée, aucun profil auxiliaire n’est adopté. Cette lecture ne commande aucun récepteur.

EN: importer reads settings.conf and auxiliary profiles as regular files without following links on Linux, using the4MiB configuration limit. FIFOs no longer block the command. Auxiliary discovery is limited to128 entries; exceeding that cap adopts no auxiliary profile. This read issues no receiver command.

### Binaire retenu par le lanceur / Retained launcher executable

FR : le garde natif ouvre sans lien les binaires current/previous avant le script et transmet leurs descripteurs. Le lancement courant et le retour arrière exécutent ces fichiers retenus, même si leur dossier est remplacé ensuite. Fichiers spéciaux et liens durs sont refusés ; les descripteurs non sélectionnés sont fermés avant exec, tout comme verrou/historique. Le descripteur choisi reste ouvert pour les scripts et le dossier bin reste retenu. Installer binaire et lanceur ensemble. Cela ne protège pas contre une modification en place du contenu par un processus ayant les mêmes droits, ni ne qualifie la purge récursive system ou la coupure électrique.

EN: the native guard opens current/previous binaries without following links before running the script, then passes their descriptors. Normal launch and rollback execute those retained files even after directory replacement. Special files and hard links are rejected; unselected descriptors close before exec, alongside lock/history. The selected descriptor remains open for scripts and bin stays retained. Install binary and launcher together. This does not prevent in-place modification by a process with the same privileges, nor qualify recursive system cleanup or power loss.
