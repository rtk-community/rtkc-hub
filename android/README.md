# Rover de RTK Community pour Android (jalon 3)

Application libre (AGPL-3.0), **sans services Google** : elle tourne aussi sur les téléphones Huawei
(EMUI, HarmonyOS 4 et antérieurs), /e/OS, LineageOS ou GrapheneOS, et vise F-Droid. Elle reprend
l'écran de GNSS Master : liaison avec le récepteur, corrections, sorties, hauteur d'instrument.

| Fonction | Ce que fait l'application |
| --- | --- |
| Récepteur en USB (câble OTG) | pilotes CDC-ACM (u-blox F9P en USB natif, CH343, CH9102, ESP32-S3), Silicon Labs CP210x, WCH CH340/CH341, FTDI ; pas de Prolific PL2303 |
| Récepteur en Bluetooth classique | profil série (SPP), appareil appairé dans les réglages du téléphone (HC-05, HC-06, ESP32) |
| Récepteur en Bluetooth LE | Nordic UART, HM-10, Microchip Transparent UART, u-blox SPS ; MTU négocié jusqu'à 247 octets |
| Récepteur en TCP/IP | ESP32 en Wi-Fi, ser2net, récepteur réseau (`hôte:port`) |
| Corrections | client NTRIP v1 et v2 de `rover-core`, plusieurs casters enregistrés, liste des points de montage lue sur le caster (`NEAR` et `VBS` en tête, puis les bases par distance), GGA envoyée au caster |
| Position fictive | toutes les applications reçoivent la position corrigée, ramenée au sol par la hauteur d'instrument, avec sa précision ; **seule voie vers SW Maps** (qui ne lit le NMEA qu'en Bluetooth ou USB, plus un lien privé réservé à GNSS Master) |
| Sortie vers QField, QGIS, Vespucci | serveur NMEA TCP (`127.0.0.1:10110` par défaut, ou ouvert au réseau local pour un ordinateur voisin) : GGA, GST, RMC, GSA, GSV inchangés, donc l'état fixe ou flottant et les précisions arrivent jusqu'au logiciel |
| Client TCP | le NMEA envoyé à un serveur distant (`hôte:port`), reconnexion de 2 à 30 s |
| Serveur NTRIP | le récepteur sert de base : ses trames RTCM 3 (ou tout son flux) poussées vers un caster, NTRIP 1 (`SOURCE`) ou 2 (`POST`), TLS au choix |
| NTRIP chiffré | TLS pour les corrections comme pour le serveur NTRIP (certificat vérifié par les autorités publiques, déjà dans `crates/ntrip`) |
| Redistribution locale | le téléphone rejoue les corrections reçues sur un port choisi (2101, point `ROVER`), pour un autre appareil du Wi-Fi ; **case décochée par défaut** ; ce flux local n'est pas chiffré |
| Relevé de points | moyenne sur 1 époque à 3 min (« fixe seulement » par défaut), ramenée au sol par la hauteur d'instrument ; exports CSV et GeoJSON (mêmes colonnes que l'application web) |
| Reprise | liaison rouverte seule après une coupure (2 s, puis jusqu'à 30 s) ; « Reconnecter » ; service de premier plan, écran éteint compris |
| Écran | état en tête (couleur) ; une action à la fois (« Démarrer », puis « Reconnecter » et « Arrêter ») ; vue du ciel ; étapes « 1. Récepteur GNSS » et « 2. Corrections » ouvertes ; relevé de points, sorties vers les autres applications et journal repliés |
| État et ciel | en tête, toujours visible : RTK fixe (vert), flottant (orange), autonome ou différentiel (bleu), pas de position (rouge), avec précision, satellites et âge des corrections ; vue du ciel (skyplot) d'après les GSV, une couleur par constellation, pastille pleine si le satellite est utilisé |
| Journal de session | chaque marche enregistre les octets du récepteur (GGA, GSV, GST…), une ligne d'état par seconde (qualité, précision, satellites, âge et état des corrections, base) et les événements ; « Exporter le journal de la session (.zip) » ; trois sessions gardées, sans mot de passe |
| Arrêt inattendu | la trace est gardée et proposée au lancement suivant (« Partager »), pour correction |
| **Relevé et carte** (en cours, `docs/rover/releve.md`) | écran à part, façon SW Maps, libre : carte (plan IGN, photographies aériennes, OSM, cadastre en surimpression ; tuiles gardées hors ligne), position et précision, **Lambert-93 et altitude NGF** (grille RAF20 de l'IGN, RAC23 en Corse) ; **couches** de points, lignes, surfaces avec attributs (texte, nombre, liste, case, date) dans un **GeoPackage** lisible par QGIS ; mesure d'un point moyenné selon des **règles dites** (fixe seulement, époques, dispersion, âge des corrections ; un refus est expliqué) ; base et repère écrits avec chaque objet ; **implantation** d'un point (saisi en Lambert-93, pris dans une couche ou sur la carte) : distance, gisement, écarts nord et est, déblai ou remblai ; exports GeoJSON, CSV, GeoPackage |

Préparation F-Droid, **sans envoi au dépôt** : métadonnées dans `fastlane/metadata/android/fr-FR/`.
`Cargo.lock` est versionné et la CI Android fige Gradle et le JDK. Une construction bit à bit
identique n'a pas été vérifiée. Aucune bibliothèque Play Services ni pistage. Le dépôt `google()`
de Gradle ne sert qu'aux outils de compilation Android. La licence est l'AGPL-3.0-or-later
(`license` dans `Cargo.toml`, texte complet dans `LICENSE` à la racine du dépôt).
La signature d'une publication reste à faire au moment de l'envoi, qui n'est pas demandé.

## Architecture

- `app/src/main/java/fr/rtkc/rover/` : Kotlin, vues du système (aucune bibliothèque AndroidX).
  Les liaisons (`UsbSerial.kt`, `Links.kt`, `BleUart.kt`) ouvrent le récepteur et lisent ses octets ;
  `RoverService.kt` les passe au cœur et écrit vers le récepteur les corrections que le cœur rend ;
  `MockLocation.kt` publie la position fictive. `ReleveActivity.kt` (relevé et carte) et `TileMap.kt`
  (carte à tuiles sans bibliothèque) n'affichent que ce que calcule le crate **`releve`** (géodésie,
  moyenne, GeoPackage, implantation), appelé par `Core.nativeReleve` (opérations JSON).
- `espace-rover/rover-android` : pont JNI vers **`rover-core`**, le cœur Rust commun avec `rtkc-rover`
  (lecture NMEA, client NTRIP, serveur NMEA). La liaison est « offerte » au cœur à chaque ouverture
  (`OfferedLinks`) ; seules des trames RTCM 3 valides sont écrites vers le récepteur.
- Le mot de passe NTRIP est gardé dans le stockage privé de l'application ; au démarrage, il est écrit
  dans un fichier privé que le cœur lit une fois, puis effacé. Il n'apparaît dans aucun journal.

## Construire

La CI (`.github/workflows/android.yml`) construit l'APK de débogage à chaque modification et le
garde 30 jours (artefact `rtkc-rover-apk-debug`). À la main :

```bash
rustup target add aarch64-linux-android armv7-linux-androideabi x86_64-linux-android
cargo install cargo-ndk
export ANDROID_NDK_HOME=…/ndk/<version>
cargo ndk -t arm64-v8a -t armeabi-v7a -t x86_64 -P 24 \
  -o android/app/src/main/jniLibs build --release --manifest-path espace-rover/Cargo.toml -p rover-android
cd android && gradle assembleDebug        # Gradle 9.9, JDK 17, SDK Android 35
```

## Premier essai sur le téléphone

1. Installer l'APK (autoriser les sources inconnues pour le navigateur ou le gestionnaire de fichiers).
2. **Récepteur** : choisir USB, Bluetooth, Bluetooth LE ou TCP/IP, puis « Choisir l'appareil ».
   En USB, brancher le récepteur ouvre l'application et donne l'autorisation d'un geste.
3. **Corrections** : « Ajouter » un caster (hôte, port, point de montage, identifiants), ou lire la
   liste des points de montage.
4. **Position fictive** (facultative, arrêtée par défaut, dans « Sorties ») : options pour les
   développeurs › « Sélectionner une application de position fictive » › Rover de RTK Community (le bouton
   de l'application y mène).
5. **QField** (libre) : Paramètres › Positionnement › récepteur TCP, `127.0.0.1`, port 10110 :
   l'état fixe ou flottant et les précisions arrivent jusqu'à QField. **SW Maps** ne lit pas le NMEA
   en TCP : activer la position fictive, et ne connecter aucun récepteur dans SW Maps (il prend
   alors la position du téléphone, qui est la position fictive). Ou bien SW Maps seul, relié
   directement au récepteur avec son propre client NTRIP, sans Rover de RTK Community.
6. « Démarrer ». L'état passe par « autonome », « RTK flottant », puis « RTK fixe ».

**ArduSimple RTK Smart Antenna (« SmartAnt »)** : Bluetooth LE par défaut (le Bluetooth classique
s'active dans son interface web) ; choisir « Bluetooth LE ». Android 14 et suivants négocient le
MTU à 517 : les écritures sont limitées à 512 octets (la version du 4/11 dépassait et s'arrêtait
dès les premières corrections, corrigé le 5/11).

**Mettre à jour l'APK** : depuis le 5/11 (10 h 35), les APK de la CI sont signés d'une clé de
débogage fixe (`android/app/debug.keystore`, empreinte SHA-256 `9C:44:76:87:…:1A:EC`) et
s'installent par-dessus la version précédente, réglages gardés. Une seule désinstallation est
nécessaire pour passer d'un APK antérieur à celui-ci. Cette clé, lisible par qui a accès au dépôt,
ne signe que les versions d'essai.
