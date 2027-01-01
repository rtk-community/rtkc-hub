# Hub de RTK Community

*[English version (short)](README.en.md)*

Le **Hub de RTK Community** est un logiciel libre pour faire tourner **son propre réseau de bases
GNSS RTK** sur un serveur à soi : il reçoit les corrections des bases, les sert aux rovers, et
offre une interface web pour suivre et gérer le réseau.

Il s'adresse aux exploitants de réseau (association, coopérative agricole, collectivité, groupe
d'utilisateurs, entreprise), aux propriétaires de bases qui veulent suivre la qualité de leur
flux, et aux développeurs qui veulent comprendre ou améliorer un réseau RTK ouvert. Les géomètres
et les agriculteurs s'y connectent avec leur rover comme à n'importe quel caster NTRIP.

Le logiciel des bases a son propre dépôt :
**Station de RTK Community**, [`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).

Pour [relier une Station](docs/contrat-api/20-appairage.md), ouvrez **Bases → Appairages**.
Donnez à la Station l’adresse indiquée. Vérifiez le nom du récepteur et la position proposée
puis cliquez sur **Accepter**. Les corrections servent d’abord à contrôler la position.
Une base acceptée automatiquement attend votre clic sur **Mettre en service**.
Avant une mise à jour : [quelle Station va avec quel hub](docs/compatibilite.md).

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/captures/hub-accueil-sombre.png">
  <img alt="Accueil de Vigie : 11 bases sur 12 diffusent, 20 rovers connectés, carte du réseau et liste des bases par pays" src="docs/captures/hub-accueil-clair.png">
</picture>

*Écran réel du logiciel. Les bases et les rovers sont fictifs : ce sont ceux du mode démonstration.*

> **Précision.** Le hub transporte et contrôle des corrections ; la précision obtenue par un
> rover dépend des bases, de la distance, du matériel et des conditions. Ce dépôt ne promet
> aucune précision centimétrique.

## Ce que fait le hub

Tout tourne dans Docker (`docker-compose.yml`). Le hub lui-même est écrit en **C23** (dossier
[`c/rtkc-hub`](c/rtkc-hub)) : c'est la version que construit et installe
`deploy/install.sh`. L'ancienne version en Rust (`crates/`) n'est plus installée ; elle reste dans
le dépôt comme **référence de comparaison** pendant la migration : les parties reprises du Rust
sont comparées à des relevés figés de ses réponses. Les fonctions ajoutées depuis (mode
démonstration, fond de carte, comptes des rovers) n'existent pas en Rust et ont leurs propres
essais.

| Fonction | Service | État |
| --- | --- | --- |
| **Caster NTRIP** versions 1 et 2 : sources, rovers, sourcetable, comptes des bases ; comptes et droits des rovers par point de montage, réglés dans Vigie ([`caster/README.md`](caster/README.md)) | `caster`, port 2101 | en service, écrit en C23 par le projet ; l'accès des rovers est ouvert tant qu'aucun compte de rover n'est créé |
| **Back-office et interface Vigie** : bases et leur cycle de vie, appairage et mises à jour des Stations, rovers et sessions, comptes (rôles, double authentification), alertes (webhook, Telegram), statistiques, métriques Prometheus (`/metrics`) | `backoffice`, port 80 sur le réseau local ; 8443 en HTTPS pour l'API des Stations | en service ; l'appairage d'une Station n'est rejoué par les essais qu'une fois par semaine |
| **Contrôle qualité** des flux, par fenêtres de 10 secondes : latence, satellites, messages, écart de position, score de santé | `qc` | en service |
| **Relais transformateur** : réécriture de la position de référence, filtrage des messages, flux republié | `transform` | en service |
| **Sauvegardes** : copie de la base chaque nuit à 02:30 (gardée 14 jours) ; archive chiffrée (`age`) à 03:15, locale ou distante, à configurer ; restauration par `deploy/restore.sh` | `backup`, minuteur de l'hôte | en service ; la sauvegarde chiffrée demande une clé de l'exploitant ; la copie de 02:30 et le script `deploy/restore.sh` n'ont pas encore été rejoués avec le hub C |
| **Mode démonstration** : tant qu'il n'y a aucune vraie base ni aucun caster public, Vigie montre une douzaine de bases et une vingtaine de rovers fictifs, marqués comme tels, jamais écrits en base ni envoyés au caster ; il s'éteint de lui-même à la première vraie base, ou dans la page « Données » de Vigie | `backoffice` | allumé par défaut |
| **PPP des bases** : position calculée comparée à la position déclarée | `ppp` | expérimental ; éteint d'origine, à allumer base par base |
| **SSR** : combinaison de flux SSR ; SSR régional par Ginan (profil Compose `ginan`) | `ssr`, `ginan` | expérimental, éteint d'origine ; le moteur Ginan lui-même n'est lancé par aucun essai du dépôt (un faux émetteur tient sa place) |
| **VBS** (station virtuelle) : réglages et suivi dans Vigie (Réseau › NEAR et VBS) ; le calcul est fait par le service externe `vbsd` de Philippe Bourcier, **publié dans son propre dépôt** ([millipede-vbs-service](https://github.com/philippebourcier/millipede-vbs-service)) et non dans celui-ci ; le dossier `tiers/vbsd/` contient sa recette et son lanceur, sans ses sources : il est téléchargé et compilé à l'installation quand la machine le permet, sauf `HUB_VBS=off`. Guide : [`docs/guides/installer-vbs.md`](docs/guides/installer-vbs.md) | `vbsd` | expérimental, éteint par défaut ; le moteur `vbsd` lui-même n'est lancé par aucun essai du dépôt (un faux moteur tient sa place) |
| **Base la plus proche** (`NEAR`) : un rover qui envoie sa position reçoit le flux d'une base du réseau, choisie par le caster | `caster` | en service, publié d'origine dans la table des sources ; le choix entre plusieurs bases et le changement de base quand le rover se déplace ne sont essayés qu'à la demande |

Les fonctions nouvelles arrivent éteintes par défaut, à trois exceptions près : le mode
démonstration (qui ne montre rien dès qu'une vraie base existe), le fond de carte de Vigie et les
opérations d'administration du VBS. Une installation neuve ne se relie à **aucun caster
extérieur** : un réseau amont se branche à la main ([`docs/reseau-amont.md`](docs/reseau-amont.md)),
et le relais du caster est éteint d'origine.

Cela ne veut pas dire « aucune sortie vers l'extérieur ». D'origine, quand un compte ouvre une
carte, le hub télécharge le fond de carte chez `tiles.openfreemap.org` ; cela se coupe dans Vigie
(Système › Données). D'autres fonctions sortent quand on s'en sert ou qu'on les règle (par
exemple les produits IGS et CODE d'un levé, Telegram). Le programme du serveur météo inclus est
téléchargé chez `ghcr.io` à l'installation ; `HUB_METEO=off` le refuse : `sudo HUB_METEO=off ./deploy/install.sh`
la première fois, dans `.env` ensuite. La météo est éteinte d'origine : une fois
allumée dans Réseau › Météo et ionosphère, ce serveur lit ses données chez `openmeteo.s3.amazonaws.com` (Amazon, États-Unis),
sans envoyer aucune position, et garde ensuite un contact avec lui jusqu'à son redémarrage, même météo éteinte. Le moteur du VBS,
éteint d'origine lui aussi, est téléchargé chez `github.com` et compilé à l'installation ; `HUB_VBS=off` le refuse de la même façon. Le système de la machine va
aussi chercher l'heure et ses mises à jour de sécurité. La liste complète des sorties n'est
vérifiée par aucun essai.

**Pas dans cette version.** Deux chantiers sont dans le dépôt sans être livrés ; rien n'en est
allumé :

- **Secours entre deux machines** ([`deploy/failover/README.md`](deploy/failover/README.md)) : les
  règles de décision sont écrites et essayées avec des doublures. Vigie a déjà la page
  Système › Secours, qui prépare et lit seulement : elle ne lance aucune bascule. Il n'y a ni
  installateur, ni essai sur deux machines, ni essai avec un vrai DNS.
- **Rover de RTK Community** (`espace-rover/`, `android/`) : en développement, sans essai sur un
  téléphone. Le hub contient déjà la page `/rover` (application web des rovers), éteinte
  d'origine : elle répond « 404 » tant qu'on ne l'allume pas dans Vigie.

Un outil à part contrôle une migration de la base de données, en lecture seule (place sur les
disques, empreintes des tables avant et après) : [`deploy/bascule/README.md`](deploy/bascule/README.md).
Il est éteint par défaut et n'a été essayé que sur des données fabriquées.

## Les pages

L'interface web du hub s'appelle **Vigie**. Elle est en français et en anglais, en thème sombre ou
clair, sur ordinateur et sur téléphone. Son menu a sept rubriques :

- **Accueil** : l'état du réseau d'un coup d'œil, avec la carte, les bases muettes et les alertes.
- **Bases** : la liste et la carte des bases, une fiche par base, leur signal, l'appairage des Stations.
- **Rovers** : les rovers connectés, leur carte et leurs comptes NTRIP.
- **Alertes** : ce qui demande votre attention, et les seuils qui déclenchent une alerte.
- **Statistiques** : le trafic et les rovers sur 24 heures, 7 jours ou 30 jours ; les historiques
  détaillés sont éteints d'origine.
- **Réseau** : le trajet des corrections, les sessions ouvertes et le caster. Les pages VBS et
  SSR et PPP (position des bases, sources SSR, Ginan) sont expérimentales.
- **Système** : le serveur, les mises à jour, les comptes et leurs droits, les données conservées.

| | |
| --- | --- |
| ![Bases : filtres par région, état et situation, carte de France des bases et détail d'une base muette](docs/captures/hub-bases.png)<br>**Bases › Liste et carte** | ![Carte des rovers en France, avec un symbole par type : géomètre, engin agricole, bateau, drone, avion](docs/captures/hub-rovers-carte.png)<br>**Rovers › Carte** |
| ![Rovers connectés : filtres, puis tableau avec type, zone, altitude, vitesse, solution et base servie](docs/captures/hub-rovers.png)<br>**Rovers › Connectés** | ![Statistiques sur 24 heures : courbe des rovers connectés et barres du trafic envoyé et reçu](docs/captures/hub-statistiques.png)<br>**Statistiques** |
| ![Sessions ouvertes : point de montage, adresse, durée et volume de chaque rover, avec un bouton pour couper](docs/captures/hub-sessions.png)<br>**Réseau › Corrections › Connexions** | <img alt="Accueil de Vigie sur un téléphone : menu, état du réseau et chiffres clés" src="docs/captures/hub-accueil-telephone.png" width="260"><br>**Accueil sur téléphone** |

*Écrans réels, données fictives du mode démonstration ; un clic agrandit l'image. Fond de carte :
© OpenFreeMap, © OpenMapTiles, données © contributeurs OpenStreetMap.*

## Installation rapide

Le hub s'installe sur un **serveur loué ou un PC**, neuf, sous **Debian 13** minimale. Le Raspberry Pi est réservé à la
[Station](https://github.com/rtk-community/rtkc-station), à côté du récepteur : il n'est pas prévu pour le hub.

### Configuration de la machine

L’installateur accepte les serveurs 64 bits **amd64** et **arm64**. Les images du Hub, du caster et de vbsd sont
construites pour vérification chaque nuit sur amd64 et chaque dimanche sur arm64 sous émulation. Les repères
ci-dessous concernent les serveurs x86. Pour Ginan sur arm64, voir [le guide Ginan](deploy/ginan/README.md).

| | Petit réseau | **Nominale** | **Optimale** |
| --- | --- | --- | --- |
| Pour quel réseau | jusqu'à 100 bases | **1 500 bases et 10 000 rovers** | la même taille avec tous les calculs, et de la marge pour grandir |
| Processeur (x86, 64 bits) | 4 cœurs | **8 cœurs** | **16 cœurs réels** |
| Mémoire | 8 Go | **32 Go** | **64 Go** |
| Disque | SSD de 250 Go | **SSD NVMe de 1 To** | **SSD NVMe de 4 To** |
| Réseau | 100 Mbit/s | **1 Gbit/s** | 1 Gbit/s |
| Ce qui tourne | caster, back-office, contrôle qualité, météo | la même chose | la même chose, plus VBS, contrôle PPP de chaque base, Ginan et 14 jours d'archive des flux |

Pour un simple essai avec quelques bases, 2 cœurs, 4 Go de mémoire et 60 Go de disque suffisent.

- **Mesuré** : 100 bases, 100 rovers et 5 utilisateurs, sur une machine simulée de 2 cœurs et 4 Go, au quart de sa
  puissance. Sur cette même petite machine, la limite était entre 300 et 400 Stations ([capacité](docs/exploitation/capacite.md)).
- **Objectif, pas encore prouvé** : 1 500 bases et 10 000 rovers. Les colonnes nominale et optimale sont calculées ; un essai sur un vrai serveur,
  avec des bases et des rovers simulés, doit les confirmer. Le tableau sera corrigé d'après ses résultats.
- **Réglages pour 1 500 bases**, dans `.env` : `QC_DETAIL_DAYS=2` (2 jours de mesures de qualité en détail, puis un résumé ;
  tout garder en détail prendrait environ 800 Go en 30 jours) et `HUB_DB_MEMORY=8g` (mémoire de la base de données, 1 Go d'origine).
- **Archive des flux**, éteinte d'origine : environ 145 Mo par base et par jour, à peu près deux fois moins une fois compressée.
  Pour 1 500 bases, comptez 110 à 220 Go par jour.
- **Trafic** : environ 14 kbit/s par rover connecté. 10 000 rovers connectés sans arrêt font 140 Mbit/s, soit environ 44 To par
  mois : vérifiez le quota de votre hébergeur.

### Installer

Connecté à la machine en SSH :

```bash
sudo apt-get update && sudo apt-get install -y curl ca-certificates
curl -fsSLO https://github.com/rtk-community/rtkc-hub/raw/main/deploy/installer-debian.sh
sudo bash installer-debian.sh       # serveur loué : ajoutez --vps
```

Sans `sudo` sur la machine : passez en root avec `su -`, et tapez les mêmes lignes sans `sudo`.

Le script [`installer-debian.sh`](deploy/installer-debian.sh) contrôle la machine, met Debian à
jour après votre accord, télécharge la dernière version **publiée**, vérifie sa signature, puis
lance l'installation dans `/opt/rtkc-hub`. S'il faut redémarrer, ou si la connexion est coupée,
**relancez la même commande** : il reprend. Tant qu'aucune version n'est publiée, il le dit et
s'arrête sans rien changer. Détails et usage sans question :
[`docs/exploitation.md`](docs/exploitation.md#installation-sur-une-debian-13-neuve).

Les versions publiées sont sur la page « Releases » du dépôt. Première version candidate :
`1.0.0-rc.1`, pour essais ([notes de version](docs/notes-de-version/1.0.0-rc.1.md)).
Pour tout faire à la main : [`docs/publication.md`](docs/publication.md), paragraphe 5. Pour
essayer l'état du jour de la branche `main`, qui n'est ni publié ni signé :
`git clone https://github.com/rtk-community/rtkc-hub`, puis `sudo ./deploy/install.sh` dans ce
dossier.

`deploy/install.sh`, que le premier script appelle, installe Docker, la synchronisation de l'heure, les mises à jour de sécurité et
WireGuard, pose un pare-feu (`--sans-pare-feu` pour s'en passer), crée les secrets dans `.env`,
construit les images sur la machine (plusieurs minutes la première fois,
durée non mesurée) et démarre l'ensemble. Il demande le mot de passe du
compte `admin` ; si vous n'en donnez pas, il en crée un et l'affiche **une seule fois**, à la
fin, avec l'adresse du back-office : notez-le. Le pare-feu est retiré de lui-même au bout de
2 minutes si vous ne le confirmez pas depuis une nouvelle session SSH ; sans terminal, il est
installé mais pas appliqué.

Les essais automatiques vérifient que l'ensemble démarre dans Docker avec un fichier `.env`
préparé comme le fait le script, sur une machine x86 et sans WireGuard. Ils jouent aussi
`installer-debian.sh` dans un conteneur Debian 13 x86, jusqu'à l'appel de `deploy/install.sh`.
`deploy/install.sh` en entier (paquets, WireGuard, pare-feu) sur Debian 13,
et l'option `--vps`, ne sont rejoués par aucun essai automatique.

- Serveur loué (VPS x86) : option `--vps`, voir
  [`docs/deploiement-vps.md`](docs/deploiement-vps.md).
- Mise à jour du hub : `cd /opt/rtkc-hub && sudo ./deploy/update.sh` (sauvegarde de la base,
  récupération du code, reconstruction, redémarrage). Un hub installé depuis une version publiée
  passe à la dernière version publiée ; s'il n'y en a pas de plus récente, elle le dit et ne change
  rien. `sudo ./deploy/update.sh main` prend le dernier code de `main`, publié ou non ; ensuite, ou
  sur un hub installé depuis `main`, la commande sans option suit `main`. Elle signale les mises à
  jour de Debian en attente, sans les installer.
- Essai sur un PC Windows avec Docker Desktop : `deploy/install.ps1` (pour essayer seulement).

**La météo est incluse, éteinte d'origine** : un serveur Open-Meteo (pression, température et humidité près des bases)
est installé à côté du hub et s'allume d'un clic dans Vigie. Voir [`docs/guides/installer-open-meteo.md`](docs/guides/installer-open-meteo.md). Il a été
essayé avec le hub hors Docker ; son conteneur n'a pas encore été lancé pour de vrai.

**La station virtuelle (VBS) aussi est éteinte d'origine** : son moteur est compilé sur le serveur en fin d'installation,
une seule fois par version, sur une machine d'au moins 1,8 Go de mémoire. Un administrateur l'allume et l'éteint d'un
clic dans Vigie. Pour ne pas l'installer : `sudo HUB_VBS=off ./deploy/install.sh`.

**Une fonction facultative a son guide pas à pas**, à suivre une fois le hub installé :

- **VBS (station virtuelle)** : [`docs/guides/installer-vbs.md`](docs/guides/installer-vbs.md).
  Le moteur de calcul n'est pas dans ce dépôt : le guide dit quoi fournir et quoi régler.

## Documentation

| Sujet | Page |
| --- | --- |
| Manuel complet (hub, Station, API) | [`docs/manuel/fr/manuel.md`](docs/manuel/fr/manuel.md) ([en anglais](docs/manuel/en/manual.md)) |
| Guide du propriétaire de base | [`docs/manuel/fr/guide-proprietaire.md`](docs/manuel/fr/guide-proprietaire.md) |
| Installer le VBS (station virtuelle) | [`docs/guides/installer-vbs.md`](docs/guides/installer-vbs.md) |
| Météo du hub (Open-Meteo, inclus) | [`docs/guides/installer-open-meteo.md`](docs/guides/installer-open-meteo.md) |
| Exploitation : sauvegardes, TLS, VPN, mises à jour | [`docs/exploitation.md`](docs/exploitation.md) |
| Restauration sur une machine neuve (pas à pas ; durées mesurées avec l'ancien hub Rust, pas encore remesurées avec le hub C) | [`docs/exploitation/restauration.md`](docs/exploitation/restauration.md) |
| Réglages sûrs par défaut | [`docs/exploitation/securite-par-defaut.md`](docs/exploitation/securite-par-defaut.md) |
| Architecture du hub C | [`docs/hub-c/architecture.md`](docs/hub-c/architecture.md) |
| IA interne du hub (dossiers et causes des pannes, par règles) | [`docs/hub-c/ia-interne.md`](docs/hub-c/ia-interne.md) |
| Quelle Station va avec quel hub, et dans quel ordre mettre à jour | [`docs/compatibilite.md`](docs/compatibilite.md) ([en anglais](docs/compatibilite.en.md)) |
| API des Stations | [`docs/contrat-api/`](docs/contrat-api/) |
| API des rovers et des développeurs | [`docs/api.md`](docs/api.md), [`docs/api-developpeurs/`](docs/api-developpeurs/) |
| Moteur GNSS (décrit pour la version Rust de référence) | [`docs/moteur.md`](docs/moteur.md) |
| Ginan (SSR régional) | [`tiers/ginan/LISEZMOI.md`](tiers/ginan/LISEZMOI.md) |
| Notes de version | [`docs/notes-de-version/1.0.0-rc.1.md`](docs/notes-de-version/1.0.0-rc.1.md) ; journal complet : [`CHANGELOG.md`](CHANGELOG.md) |
| Publier une version, vérifier une version téléchargée | [`docs/publication.md`](docs/publication.md) |

## Licence

**GNU Affero General Public License, version 3 ou ultérieure** (AGPL-3.0-or-later) : texte
complet dans [`LICENSE`](LICENSE). Le code et les données repris d'autres projets gardent leur
licence ; ils sont listés avec leur origine et leur version dans [`THIRD_PARTY.md`](THIRD_PARTY.md)
(ceux du caster dans [`caster/THIRD_PARTY.md`](caster/THIRD_PARTY.md)).

Le bas des pages de Vigie et des pages publiques mène au code source du hub. Si vous ouvrez à
d'autres un hub que vous avez modifié, donnez l'adresse de votre code dans `HUB_SOURCE_URL`
(`.env`) : l'article 13 de la licence le demande.

Le fichier des antennes `igs20.atx` de l'IGS (International GNSS Service) n'est pas dans le
dépôt : il est téléchargé chez l'IGS. Citation recommandée par l'IGS :

> Johnston, G., Riddell, A., Hausler, G. (2017). The International GNSS Service. In: Teunissen,
> P.J.G., Montenbruck, O. (eds), *Springer Handbook of Global Navigation Satellite Systems*,
> pp. 967–982. Springer, Cham. https://doi.org/10.1007/978-3-319-42928-1_33

## Contribuer

- **Questions et problèmes** : les issues du dépôt. Donnez la version (`git log -1`), ce que vous
  avez fait, ce que vous avez vu et ce que vous attendiez. Ne mettez jamais de mot de passe, de
  clé ou de jeton dans une issue.
- **Propositions de code** : elles sont ouvertes, en brouillon, avec un seul sujet par demande de
  fusion (pull request). Voir [`CONTRIBUTING.md`](CONTRIBUTING.md).
- **Pas de support garanti.** Le logiciel est fourni tel quel, sans garantie, dans les termes de
  la licence. Un caster mal réglé peut envoyer de mauvaises corrections : vérifiez vos réglages
  avant la mise en service.

## Sécurité

Ne signalez **jamais** une faille dans une issue publique : voir [`SECURITY.md`](SECURITY.md)
(signalement privé de GitHub, réglages sûrs par défaut). Ne publiez pas l'administration du hub
sur internet : gardez-la sur le réseau local ou derrière un accès que vous contrôlez.
