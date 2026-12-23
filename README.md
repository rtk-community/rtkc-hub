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

![Page d'accueil du back-office : état du réseau, carte des bases, alertes, rovers connectés](docs/captures/hub-accueil.png)

*Maquette de la page d'accueil. Toutes les valeurs sont inventées ; l'écran du logiciel peut
différer.*

> **Précision.** Le hub transporte et contrôle des corrections ; la précision obtenue par un
> rover dépend des bases, de la distance, du matériel et des conditions. Ce dépôt ne promet
> aucune précision centimétrique.

## Ce que fait le hub

Tout tourne dans Docker (`docker-compose.yml`). Le hub lui-même est écrit en **C23** (dossier
[`c/rtkc-hub`](c/rtkc-hub)) : c'est la version que construit et installe
`deploy/install.sh`. L'ancienne version en Rust (`crates/`) n'est plus installée ; elle reste dans
le dépôt comme **référence de comparaison** pendant la migration : chaque partie du C est essayée
contre elle sur les mêmes entrées.

| Fonction | Service | État |
| --- | --- | --- |
| **Caster NTRIP** versions 1 et 2 : sources, rovers, sourcetable, comptes et droits par point de montage ([`caster/README.md`](caster/README.md)) | `caster`, port 2101 | en service, écrit en C23 par le projet |
| **Back-office et interface Vigie** : bases et leur cycle de vie, appairage et mises à jour des Stations, rovers et sessions, comptes (rôles, double authentification), alertes (webhook, Telegram), statistiques, métriques Prometheus (`/metrics`) | `backoffice`, port 80 sur le réseau local ; 8443 en HTTPS pour l'API des Stations | en service |
| **Contrôle qualité** des flux, par fenêtres de 10 secondes : latence, satellites, messages, écart de position, score de santé | `qc` | en service |
| **Relais transformateur** : réécriture de la position de référence, filtrage des messages, flux republié | `transform` | en service |
| **Sauvegardes** : copie de la base chaque nuit à 02:30 (gardée 14 jours) ; archive chiffrée (`age`) à 03:15, locale ou distante, à configurer ; restauration par `deploy/restore.sh` | `backup`, minuteur de l'hôte | en service ; la sauvegarde chiffrée demande une clé de l'exploitant |
| **Mode démonstration** : tant qu'il n'y a aucune vraie base ni aucun caster public, Vigie montre une douzaine de bases et une vingtaine de rovers fictifs, marqués comme tels, jamais écrits en base ni envoyés au caster ; il s'éteint de lui-même à la première vraie base, ou dans la page « Données » de Vigie | `backoffice` | allumé par défaut |
| **PPP des bases** : position calculée comparée à la position déclarée | `ppp` | expérimental, au repos tant qu'aucune base n'est suivie |
| **SSR** : combinaison de flux SSR ; SSR régional par Ginan (profil Compose `ginan`) | `ssr`, `ginan` | expérimental |
| **VBS** (station virtuelle) : réglages et suivi dans Vigie (Réseau › VBS) ; le calcul est fait par le service externe `vbsd` de Philippe Bourcier, **publié dans son propre dépôt** ([millipede-vbs-service](https://github.com/philippebourcier/millipede-vbs-service)) et non dans celui-ci ; la recette `deploy/docker/vbsd.Dockerfile` le télécharge et le compile à la demande (service Compose sous le profil `vbs`). Guide : [`docs/guides/installer-vbs.md`](docs/guides/installer-vbs.md) | `vbsd` | expérimental, éteint par défaut |
| **Base la plus proche** (`NEAR`) dans le caster | `caster` | en construction |
| **Bascule entre deux machines** ([`deploy/failover/README.md`](deploy/failover/README.md)) et outil de contrôle avant bascule, en lecture seule ([`deploy/bascule/README.md`](deploy/bascule/README.md)) | — | en développement, pas prêt pour un déploiement |
| **Rover de RTK Community** : programme et application Android (`espace-rover/`, `android/`) | — | en développement |

Les fonctions nouvelles arrivent éteintes par défaut (seule exception : le mode démonstration,
qui ne montre rien dès qu'une vraie base existe). Une installation neuve ne se relie à **aucun
caster extérieur** : un réseau amont se branche à la main ([`docs/reseau-amont.md`](docs/reseau-amont.md)).

## Installation rapide

Il n'y a pas encore de version publiée (« Release ») : on installe depuis le dépôt. Les
versions à venir seront signées ; la façon de vérifier une version téléchargée avant de
l'installer est décrite dans [`docs/publication.md`](docs/publication.md), paragraphe 5. La machine
visée est un petit serveur ARM64 (par exemple un Raspberry Pi 5) sous **Debian 13** minimale.

```bash
sudo apt-get update && sudo apt-get install -y git
git clone https://github.com/rtk-community/rtkc-hub && cd rtkc-hub
sudo ./deploy/install.sh            # options : sudo ./deploy/install.sh --help
```

Le script installe Docker, la synchronisation de l'heure, les mises à jour de sécurité et
WireGuard, pose un pare-feu (`--sans-pare-feu` pour s'en passer), crée les secrets dans `.env`,
construit les images sur la machine (15 à 30 minutes la première fois sur un Raspberry Pi) et
démarre l'ensemble. À la fin, il affiche l'adresse du back-office et le mot de passe du compte
`admin` **une seule fois** : notez-le.

- Serveur loué (VPS x86) : `sudo ./deploy/install.sh --vps`, voir
  [`docs/deploiement-vps.md`](docs/deploiement-vps.md).
- Choix de la machine : [`docs/materiel/micro-ordinateurs.md`](docs/materiel/micro-ordinateurs.md).
- Mise à jour : `sudo ./deploy/update.sh` (sauvegarde de la base, récupération du code,
  reconstruction, redémarrage).
- Essai sur un PC Windows avec Docker Desktop : `deploy/install.ps1` (pour essayer seulement).

**Deux fonctions facultatives ont leur guide pas à pas**, à suivre une fois le hub installé :

- **VBS (station virtuelle)** : [`docs/guides/installer-vbs.md`](docs/guides/installer-vbs.md).
  Le moteur de calcul n'est pas dans ce dépôt : le guide dit quoi fournir et quoi régler.
- **Open-Meteo** (pression, température et humidité près des bases, en ligne ou sur un serveur
  local) : [`docs/guides/installer-open-meteo.md`](docs/guides/installer-open-meteo.md).

## Documentation

| Sujet | Page |
| --- | --- |
| Manuel complet (hub, Station, API) | [`docs/manuel/fr/manuel.md`](docs/manuel/fr/manuel.md) ([en anglais](docs/manuel/en/manual.md)) |
| Guide du propriétaire de base | [`docs/manuel/fr/guide-proprietaire.md`](docs/manuel/fr/guide-proprietaire.md) |
| Installer le VBS (station virtuelle) | [`docs/guides/installer-vbs.md`](docs/guides/installer-vbs.md) |
| Installer Open-Meteo (en ligne ou serveur local) | [`docs/guides/installer-open-meteo.md`](docs/guides/installer-open-meteo.md) |
| Exploitation : sauvegardes, TLS, VPN, mises à jour | [`docs/exploitation.md`](docs/exploitation.md) |
| Restauration sur une machine neuve (pas à pas, durées mesurées) | [`docs/exploitation/restauration.md`](docs/exploitation/restauration.md) |
| Réglages sûrs par défaut | [`docs/exploitation/securite-par-defaut.md`](docs/exploitation/securite-par-defaut.md) |
| Architecture du hub C | [`docs/hub-c/architecture.md`](docs/hub-c/architecture.md) |
| API des Stations | [`docs/contrat-api/`](docs/contrat-api/) |
| API des rovers et des développeurs | [`docs/api.md`](docs/api.md), [`docs/api-developpeurs/`](docs/api-developpeurs/) |
| Moteur GNSS (décrit pour la version Rust de référence) | [`docs/moteur.md`](docs/moteur.md) |
| Ginan (SSR régional) | [`deploy/ginan/README.md`](deploy/ginan/README.md) |
| Notes de version | [`CHANGELOG.md`](CHANGELOG.md) |
| Publier une version, vérifier une version téléchargée | [`docs/publication.md`](docs/publication.md) |

## Licence

**GNU Affero General Public License, version 3 ou ultérieure** (AGPL-3.0-or-later) : texte
complet dans [`LICENSE`](LICENSE). Le code et les données repris d'autres projets gardent leur
licence ; ils sont listés avec leur origine et leur version dans [`THIRD_PARTY.md`](THIRD_PARTY.md)
(ceux du caster dans [`caster/THIRD_PARTY.md`](caster/THIRD_PARTY.md)).

Le fichier des antennes `igs20.atx` de l'IGS (International GNSS Service) n'est pas dans le
dépôt : il est téléchargé chez l'IGS. Citation recommandée par l'IGS :

> Johnston, G., Riddell, A., Hausler, G. (2017). The International GNSS Service. In: Teunissen,
> P.J.G., Montenbruck, O. (eds), *Springer Handbook of Global Navigation Satellite Systems*,
> pp. 967–982. Springer, Cham. https://doi.org/10.1007/978-3-319-42928-1_33

## Contribuer

- **Questions et problèmes** : les issues du dépôt. Donnez la version (`git log -1`), ce que vous
  avez fait, ce que vous avez vu et ce que vous attendiez. Ne mettez jamais de mot de passe, de
  clé ou de jeton dans une issue.
- **Propositions de code** : le projet n'accepte pas encore de demandes de fusion (pull requests)
  extérieures. Signalez plutôt le problème ou l'idée dans une issue.
- **Pas de support garanti.** Le logiciel est fourni tel quel, sans garantie, dans les termes de
  la licence. Un caster mal réglé peut envoyer de mauvaises corrections : vérifiez vos réglages
  avant la mise en service.

## Sécurité

Ne signalez **jamais** une faille dans une issue publique : voir [`SECURITY.md`](SECURITY.md)
(signalement privé de GitHub, réglages sûrs par défaut). Ne publiez pas l'administration du hub
sur internet : gardez-la sur le réseau local ou derrière un accès que vous contrôlez.
