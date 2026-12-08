# Hub de RTK Community

**[Français](#français)** · **[English](#english)**

## Français

[English version](#english)

Le **Hub de RTK Community** sert à faire tourner un réseau de bases GNSS RTK sur un serveur à
soi. Il réunit trois éléments :

- un **caster NTRIP** : il reçoit les corrections des bases et les sert aux rovers ;
- un **hub** : il gère les bases et les rovers, contrôle en continu la qualité des flux et
  surveille le réseau ;
- un **back-office** : l'interface web qui sert à faire tout cela.

Le caster est un programme **indépendant**, écrit en C23 de zéro par le projet. Il ne copie et
ne modifie aucun autre caster. Le hub et son caster fonctionnent seuls, avec vos propres bases.
Si vous le souhaitez, ils peuvent aussi se relier à un réseau existant.

Le logiciel des bases a son propre dépôt :
**Station de RTK Community**, [`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).

![Page d'accueil du back-office : état du réseau, carte des bases, alertes, rovers connectés](docs/captures/hub-accueil.png)

*Maquette de la page d'accueil du back-office. Toutes les valeurs sont inventées ; le nom du réseau est flouté. L'écran du logiciel peut différer.*

### À qui ça sert

- **À ceux qui veulent leur propre réseau RTK** : une association, une coopérative agricole, une
  collectivité, un groupe d'utilisateurs, une entreprise. Ils font tourner le caster et le hub
  sur leur machine, sans dépendre d'un service extérieur.
- **Aux propriétaires de bases**. Ils inscrivent leur base, suivent sa qualité et reçoivent les
  alertes qui la concernent.
- **Aux utilisateurs de rovers**. Ils se connectent au caster comme à n'importe quel caster
  NTRIP. Un point de montage `NEAR`, qui choisit pour eux la base la plus proche, est dans le
  caster, mais son étape de conception n'est pas encore finie (voir `caster/README.md`).

### Installation

La machine visée est un petit serveur ARM64, par exemple un Raspberry Pi, sous Debian 13
minimale. Pour un serveur loué (VPS x86), voir [`docs/deploiement-vps.md`](docs/deploiement-vps.md).
Pour choisir la machine, voir [`docs/materiel/micro-ordinateurs.md`](docs/materiel/micro-ordinateurs.md).

```bash
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/rtk-community/rtkc-hub && cd rtkc-hub
sudo ./deploy/install.sh
```

Le script fait tout le reste :

- il installe Docker, la synchronisation de l'heure, les mises à jour de sécurité et WireGuard ;
- il pose un pare-feu (option `--sans-pare-feu` pour s'en passer) ;
- il crée les secrets dans `.env` ;
- il construit les images sur la machine (15 à 30 minutes la première fois) et démarre
  l'ensemble ;
- à la fin, il affiche l'adresse du back-office et le mot de passe du compte `admin`, **une seule
  fois** : notez-le.

Une installation neuve **ne se relie à aucun caster extérieur**. Pour brancher un réseau amont,
voir [`docs/reseau-amont.md`](docs/reseau-amont.md). Ce réseau peut être, par exemple, un réseau
communautaire comme Centipède, si ses conditions d'usage le permettent. Cette page n'engage
aucun réseau.

Pour l'exploitation courante (sauvegardes, restauration, VPN, TLS, mises à jour), voir
[`docs/exploitation.md`](docs/exploitation.md).

Pour un essai sur un PC Windows x64 avec Docker Desktop, il y a `deploy/install.ps1`. C'est la
même pile, sans WireGuard, et elle sert aux essais seulement.

### Ce qui tourne sur le serveur

| Service | Port | Rôle |
| --- | --- | --- |
| caster | 2101/tcp | caster NTRIP (versions 1 et 2), relais d'un caster amont s'il est réglé ; base virtuelle `NEAR` (base la plus proche du rover) pas encore finie |
| backoffice | 80/tcp | back-office web, API `/api/v1`, `/health`, métriques `/metrics` |
| WireGuard | 51820/udp | tunnel chiffré des bases vers le caster |
| qc, transform, ppp, ssr | — | contrôle qualité, relais transformateur, PPP des bases, combinaison SSR |
| db, backup | — | PostgreSQL, sauvegarde quotidienne de la base de données |

### Ce que fait le back-office

| Domaine | Fonctions |
| --- | --- |
| Bases | inscription par un opérateur ou en libre-service ; vie d'une base : validation, active, dégradée, quarantaine, archivée ; position de référence ; table des sources et fichier d'accès du caster générés et rechargés à chaud |
| Stations | appairage d'une Station de RTK Community par un code ; mises à jour proposées aux Stations, par lots |
| Rovers | sessions en direct et historique, qualité de la position, base servie et distance, carte ; modération (signalements, coupure, blocage) |
| Qualité | contrôle en temps réel par fenêtres de 10 secondes : latence, satellites par constellation, messages présents, écart de position ; score de santé de 0 à 100 |
| Surveillance | diagnostic de chaque base, changements d'état automatiques réglables, alertes par webhook ou Telegram, métriques Prometheus |
| Moteur GNSS | PPP des bases (écart à la position déclarée), combinaison de flux SSR, post-traitement de fichiers ([`docs/moteur.md`](docs/moteur.md)) |
| Relais | réécriture de la position de référence, filtrage des messages, flux republié sous un autre point de montage |
| Statistiques | trafic, disponibilité, rovers, export CSV |
| Comptes | rôles admin, opérateur, propriétaire et lecteur ; double authentification ; mots de passe protégés par argon2 |
| Serveur | état de la machine, mises à jour du système et du hub demandées depuis l'interface, sauvegarde chiffrée chaque nuit |

### Contenu du dépôt

| Dossier | Contenu |
| --- | --- |
| `caster/` | le caster NTRIP, en C23 ([`caster/README.md`](caster/README.md)) |
| `crates/hub` | le hub et le back-office, en Rust : c'est la version installée |
| `c/` | la réécriture du hub en C23, en cours ; chaque partie est comparée à la version Rust |
| `crates/gnss-codec`, `crates/ntrip`, `crates/gnss-engine` | décodage RTCM 3, NTRIP, moteur GNSS |
| `c_port/` | réécriture en C23 des bibliothèques partagées |
| `espace-rover/`, `android/` | Rover de RTK Community (programme et application Android), en développement |
| `deploy/` | installation, mise à jour, sauvegarde et restauration |
| `docs/` | documentation : architecture, API, exploitation, manuel |

### Licence et crédits

- Licence : **GNU Affero General Public License, version 3 ou ultérieure**
  (AGPL-3.0-or-later). Le texte complet est dans [`LICENSE`](LICENSE).
- Le code et les données repris d'autres projets gardent leur licence. Ils sont tous listés,
  avec leur origine et leur version, dans [`THIRD_PARTY.md`](THIRD_PARTY.md) (celles du caster
  dans [`caster/THIRD_PARTY.md`](caster/THIRD_PARTY.md)). Ce sont notamment : SQLite (domaine
  public), Apache ECharts (Apache-2.0), des tables tirées de `rtcm-rs`, `qrcode`,
  `pulldown-cmark` (MIT ou Apache-2.0), les fonds de carte Natural Earth (domaine public) et
  IGN ADMIN EXPRESS (Licence Ouverte 2.0), et les polices Bricolage Grotesque et IBM Plex
  (OFL 1.1).
- La station virtuelle (VBS) s'appuie, en option, sur le service tiers `vbsd` (BSD-3), qui
  utilise MRTKLIB (BSD-2). Ce service n'est pas fourni dans ce dépôt.
- Le fichier des antennes `igs20.atx` de l'IGS (International GNSS Service) n'est pas dans le
  dépôt : il est téléchargé chez l'IGS. Citation recommandée par l'IGS :

  > Johnston, G., Riddell, A., Hausler, G. (2017). The International GNSS Service. In: Teunissen,
  > P.J.G., Montenbruck, O. (eds), *Springer Handbook of Global Navigation Satellite Systems*,
  > pp. 967–982. Springer, Cham. https://doi.org/10.1007/978-3-319-42928-1_33

### Aide

- **Documentation** : le manuel ([`docs/manuel/fr/manuel.md`](docs/manuel/fr/manuel.md),
  [en anglais](docs/manuel/en/manual.md)), le guide du propriétaire de base
  ([`docs/manuel/fr/guide-proprietaire.md`](docs/manuel/fr/guide-proprietaire.md)) et
  l'exploitation ([`docs/exploitation.md`](docs/exploitation.md)).
- **Questions et problèmes** : les issues du dépôt. Écrivez la version, ce que vous avez fait, ce
  que vous avez vu et ce que vous attendiez. Ne mettez jamais de mot de passe, de clé ou de jeton
  dans une issue.
- **Faille de sécurité** : n'ouvrez pas d'issue publique. Passez par le signalement privé de
  GitHub (onglet Security, « Report a vulnerability »).
- **Pas de support garanti.** Le logiciel est fourni tel quel, sans garantie, dans les termes de
  la licence. Personne ne s'engage à répondre, ni dans un délai. Un caster mal réglé peut envoyer
  de mauvaises corrections : vérifiez vos réglages avant la mise en service.

### Voir aussi

- **Station de RTK Community**, le logiciel des bases :
  [`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).

## English

[Version française](#français)

The **Hub de RTK Community** is for running a network of GNSS RTK bases on your own server. It
brings together three parts:

- an **NTRIP caster**: it receives corrections from the bases and serves them to rovers;
- a **hub**: it manages bases and rovers, continuously checks stream quality and watches the
  network;
- a **back-office**: the web interface used to do all of this.

The caster is an **independent** program, written from scratch in C23 by the project. It copies
or modifies no other caster. The hub and its caster work on their own, with your own bases. If
you wish, they can also connect to an existing network.

The base station software has its own repository:
**Station de RTK Community**, [`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).

![Back-office home page: network status, map of bases, alerts, connected rovers](docs/captures/hub-accueil.png)

*Mock-up of the back-office home page. All values are made up; the network name is blurred. The software screen may differ.*

### Who it is for

- **Those who want their own RTK network**: an association, a farming cooperative, a local
  authority, a user group, a company. They run the caster and the hub on their machine, without
  depending on an outside service.
- **Base owners**. They register their base, follow its quality and receive the alerts that
  concern it.
- **Rover users**. They connect to the caster like any NTRIP caster. A `NEAR` mountpoint, which
  picks the nearest base for them, is in the caster, but its design step is not finished yet (see
  `caster/README.md`).

### Installation

The target machine is a small ARM64 server, for example a Raspberry Pi, running a minimal
Debian 13. For a rented server (x86 VPS), see [`docs/deploiement-vps.md`](docs/deploiement-vps.md)
(in French). To choose the machine, see
[`docs/materiel/micro-ordinateurs.md`](docs/materiel/micro-ordinateurs.md) (in French).

```bash
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/rtk-community/rtkc-hub && cd rtkc-hub
sudo ./deploy/install.sh
```

The script does the rest:

- it installs Docker, time synchronisation, security updates and WireGuard;
- it sets up a firewall (option `--sans-pare-feu` to skip it);
- it creates the secrets in `.env`;
- it builds the images on the machine (15 to 30 minutes the first time) and starts everything;
- at the end, it shows the back-office address and the password of the `admin` account, **only
  once**: write it down.

A new installation **connects to no outside caster**. To connect an upstream network, see
[`docs/reseau-amont.md`](docs/reseau-amont.md) (in French). This network can be, for example, a
community network such as Centipède, if its terms of use allow it. This page commits no network.

For day-to-day operation (backups, restore, VPN, TLS, updates), see
[`docs/exploitation.md`](docs/exploitation.md) (in French).

For a test on a Windows x64 PC with Docker Desktop, there is `deploy/install.ps1`. It is the
same stack, without WireGuard, and it is for tests only.

### What runs on the server

| Service | Port | Role |
| --- | --- | --- |
| caster | 2101/tcp | NTRIP caster (versions 1 and 2), relay of an upstream caster if set; `NEAR` virtual base (base nearest to the rover) not finished yet |
| backoffice | 80/tcp | web back-office, `/api/v1` API, `/health`, `/metrics` metrics |
| WireGuard | 51820/udp | encrypted tunnel from the bases to the caster |
| qc, transform, ppp, ssr | — | quality control, transforming relay, PPP of the bases, SSR combination |
| db, backup | — | PostgreSQL, daily database backup |

### What the back-office does

| Area | Functions |
| --- | --- |
| Bases | registration by an operator or self-service; base life cycle: validation, active, degraded, quarantine, archived; reference position; caster source table and access file generated and hot-reloaded |
| Stations | pairing a Station de RTK Community with a code; updates offered to Stations, in batches |
| Rovers | live sessions and history, position quality, base served and distance, map; moderation (reports, disconnection, blocking) |
| Quality | real-time control in 10-second windows: latency, satellites per constellation, messages present, position offset; health score from 0 to 100 |
| Monitoring | diagnosis of each base, adjustable automatic state changes, alerts by webhook or Telegram, Prometheus metrics |
| GNSS engine | PPP of the bases (offset from the declared position), SSR stream combination, file post-processing ([`docs/moteur.md`](docs/moteur.md), in French) |
| Relay | rewriting of the reference position, message filtering, stream republished under another mountpoint |
| Statistics | traffic, availability, rovers, CSV export |
| Accounts | admin, operator, owner and viewer roles; two-factor authentication; passwords protected by argon2 |
| Server | machine status, system and hub updates requested from the interface, encrypted backup every night |

### Repository content

| Folder | Content |
| --- | --- |
| `caster/` | the NTRIP caster, in C23 ([`caster/README.md`](caster/README.md), in French) |
| `crates/hub` | the hub and back-office, in Rust: this is the installed version |
| `c/` | the hub rewrite in C23, in progress; each part is compared with the Rust version |
| `crates/gnss-codec`, `crates/ntrip`, `crates/gnss-engine` | RTCM 3 decoding, NTRIP, GNSS engine |
| `c_port/` | C23 rewrite of the shared libraries |
| `espace-rover/`, `android/` | Rover de RTK Community (program and Android app), in development |
| `deploy/` | installation, update, backup and restore |
| `docs/` | documentation: architecture, API, operation, manual |

### License and credits

- License: **GNU Affero General Public License, version 3 or later** (AGPL-3.0-or-later). The full
  text is in [`LICENSE`](LICENSE).
- Code and data taken from other projects keep their license. They are all listed, with their
  origin and version, in [`THIRD_PARTY.md`](THIRD_PARTY.md) (those of the caster in
  [`caster/THIRD_PARTY.md`](caster/THIRD_PARTY.md)). They include: SQLite (public domain),
  Apache ECharts (Apache-2.0), tables taken from `rtcm-rs`, `qrcode`, `pulldown-cmark` (MIT or
  Apache-2.0), the Natural Earth (public domain) and IGN ADMIN EXPRESS (Licence Ouverte 2.0) base
  maps, and the Bricolage Grotesque and IBM Plex fonts (OFL 1.1).
- The virtual base station (VBS) relies, as an option, on the third-party service `vbsd` (BSD-3),
  which uses MRTKLIB (BSD-2). This service is not provided in this repository.
- The IGS (International GNSS Service) antenna file `igs20.atx` is not in the repository: it is
  downloaded from the IGS. Citation recommended by the IGS:

  > Johnston, G., Riddell, A., Hausler, G. (2017). The International GNSS Service. In: Teunissen,
  > P.J.G., Montenbruck, O. (eds), *Springer Handbook of Global Navigation Satellite Systems*,
  > pp. 967–982. Springer, Cham. https://doi.org/10.1007/978-3-319-42928-1_33

### Help

- **Documentation**: the manual ([in English](docs/manuel/en/manual.md),
  [`docs/manuel/fr/manuel.md`](docs/manuel/fr/manuel.md) in French), the base owner's guide
  ([`docs/manuel/fr/guide-proprietaire.md`](docs/manuel/fr/guide-proprietaire.md), in French) and
  operation ([`docs/exploitation.md`](docs/exploitation.md), in French).
- **Questions and problems**: the repository issues. Give the version, what you did, what you saw
  and what you expected. Never put a password, a key or a token in an issue.
- **Security vulnerability**: do not open a public issue. Use GitHub private reporting (Security
  tab, "Report a vulnerability").
- **No guaranteed support.** The software is provided as is, without warranty, under the terms of
  the license. Nobody commits to answering, nor within any time. A badly set up caster can send
  wrong corrections: check your settings before putting it into service.

### See also

- **Station de RTK Community**, the base station software:
  [`rtk-community/rtkc-station`](https://github.com/rtk-community/rtkc-station).
