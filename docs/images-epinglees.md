# Images de base épinglées et empreintes des versions publiées

## Images de base des Dockerfile

Chaque ligne `FROM` d'un Dockerfile du dépôt désigne son image de base sous la forme
`nom:version@sha256:<empreinte>` : la version reste lisible, l'empreinte fixe l'image au bit près
(une image republiée sous la même version n'entre pas sans qu'on change l'empreinte). Un
commentaire au-dessus dit la version et la date du relevé.

| Dockerfile | Image de base | Empreinte (index multi-architecture) |
| --- | --- | --- |
| `deploy/docker/hub.Dockerfile` (deux étapes) | `debian:trixie-slim` | `sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979` |
| `deploy/docker/station.Dockerfile` (deux étapes) | `debian:trixie-slim` | même empreinte |
| `tiers/vbsd/Dockerfile` (deux étapes) | `debian:trixie-slim` | même empreinte |
| `deploy/frontal/Dockerfile` | `nginx:1.30-alpine` | `sha256:83cc137be6094da4a311e2882a048eb15d463ff06250f4c05dd611d27468bdce` |
| `tiers/ginan/Dockerfile` (`ARG BASE`) | `ubuntu:24.04` | `sha256:541f4bc68ba6724c7bbf055e3f8e9fd1be134f690a5521a22e7904249ed82f09` |
| `scripts/capacite/hub-rust.Dockerfile` | `rust:1-slim-trixie`, `debian:trixie-slim` | `sha256:80ef3a39857119e38e07dec5b547e64e0834a0454a94786fd3b4addf82d18f97`, même empreinte Debian |
| `deploy/docker/caster.Dockerfile` | `debian:trixie-slim` | même empreinte |

Relevé du 22/12/2026, en lecture seule, sur deux miroirs publics des images officielles de Docker
Hub qui donnent la même empreinte (`mirror.gcr.io` et `public.ecr.aws/docker/library`). Les
index couvrent amd64 et arm64 (Raspberry Pi).

**Contrôle** : `python3 -I tools/images_epinglees.py controle` échoue si une ligne `FROM` n'est pas
épinglée (image sans empreinte, empreinte mal formée, version absente, variable sans valeur) ;
`--essai` vérifie l'outil lui-même. Les deux tournent dans la CI (`ci.yml`, avec les outils de
paquet). La copie épinglée du caster (`caster/`) a ses propres règles et n'est pas contrôlée ici.

**Changer d'image** (nouvelle version de Debian, correctif de sécurité) : relever l'empreinte de
l'index, par exemple `docker buildx imagetools inspect debian:trixie-slim` (ligne `Digest:`) ou
`docker manifest inspect -v` ; la reporter dans le Dockerfile avec la date du relevé ; reconstruire
et passer les essais de l'image.

**Savoir qu'il faut en changer** : la veille hebdomadaire (`scripts/veille-outils.py`, flux
`veille-outils.yml`) demande aux registres l'empreinte actuelle des images de `deploy/` et du banc de capacité et signale un
écart dans l'issue « Veille des outils ». Dependabot n'est pas employé pour cela (son code, lu le 29/12/2026) : il laisse de côté, sauf
option encore à l'essai chez lui, les `FROM ${VARIABLE}` (caster, Ginan) ; il ne changerait ni cette page ni `THIRD_PARTY.md` ;
et chaque proposition lancerait toute la CI.

## Bases de données

`docker-compose.yml` nomme PostgreSQL et MongoDB par leur version complète et leur empreinte (index amd64 et
arm64), relevées le 29/12/2026 :

| Service | Image | Empreinte |
| --- | --- | --- |
| `db` et `backup` | `postgres:19.0` | `sha256:a3b48114862b375a73475637947e96ac529f8833eb805f85e9b3c7257e5f03e8` |
| `ginan-mongo` | `mongo:7.0.50` | `sha256:2e7d41a1f44c2298ee549ab9be485f1e09fc80864b39d55b2a738d7bd8651208` |

Un hub installé reçoit donc un correctif avec une version du hub : `update.sh` recrée le service quand cette
ligne change, et Docker télécharge l'image qui manque. Avec `postgres:19` seul, il gardait l'image de son
premier jour, et un hub neuf prenait la dernière parue sans essai du projet.

**Passer un correctif** (19.0 à 19.1) : lire les notes de version (certaines demandent de refaire des index), changer
les deux lignes de `docker-compose.yml` et celle de `.github/workflows/ci.yml`, puis jouer
`tests/local/probe-montee-postgresql.sh` et les essais du hub. `controle` refuse une version incomplète, une image sans
empreinte, ou deux images PostgreSQL différentes. Les autres outils lisent la référence avec
`python3 -I tools/images_epinglees.py image postgres`. **Changer de version majeure** demande une montée des données :
[`exploitation/montee-postgresql.md`](exploitation/montee-postgresql.md).

## Images externes du fichier Compose

La commande `controle` vérifie aussi les autres images externes de `docker-compose.yml`, y compris les valeurs
par défaut. Les images du Hub, du caster, du frontal et de vbsd portant la mention `:local` sont construites
sur place. Les réglages propres à une installation ne sont pas lus.

| Image | Empreinte vérifiée le 01/01/2027 | Architectures Linux de cette image |
| --- | --- | --- |
| `gnssanalysis/ginan:v4.1.4` | `sha256:9f4b1f3060a6e237dc338239e525f52a6088c9c5b26022fe6b6b8bb4b3596b9f` | amd64 |
| `certbot/certbot:v5.12.1` | `sha256:413b8d8eecba42541b89c2e0fa9bcc858ac110447371a7f4fd79b789283344dc` | amd64, arm64, arm/v6 |

Le manifeste fourni pour Ginan ne vise que amd64. Sur un serveur ARM, pour ce profil facultatif,
préparer l’image adaptée avec `tiers/ginan/Dockerfile` et renseigner `GINAN_IMAGE`.
Pour contrôler une mise à jour, vérifier le manifeste de chaque référence avec
`docker buildx imagetools inspect`, puis son contenu avec `docker buildx imagetools inspect --raw`
et `sha256sum`. Reporter l’empreinte entière, sans choisir une sous-image de l’index de Certbot.

`python3 -I tools/images_epinglees.py compose` liste, pour information, les images des fichiers
docker-compose qui ne sont pas épinglées.

## Empreintes des artefacts d'une version publiée

**Version du hub.** C'est le flux de publication qui écrit `SHA256SUMS` et le signe : une
version porte l'archive des sources `rtkc-hub-<version>.tar.gz`, `SHA256SUMS` (son empreinte) et
`SHA256SUMS.sig` (la signature de `SHA256SUMS` par la clé de publication). La marche à suivre,
et la vérification avant d'installer, sont dans [`publication.md`](publication.md). Une empreinte
seule dit qu'un fichier n'est pas abîmé ; c'est la signature qui dit qu'il vient du projet.

**Autres fichiers**, hors du flux de publication : `tools/paquet/journal-publication.py` sait
écrire un fichier d'empreintes au même format pour une liste de fichiers donnée, par exemple :

    python3 -I tools/paquet/journal-publication.py empreintes notes.md canal.txt --sortie SHA256SUMS

Format de `sha256sum` (une ligne `<empreinte>  <nom>` par fichier, triée) ; on le vérifie avec
`sha256sum -c SHA256SUMS`. L'outil refuse une liste vide, un fichier absent ou vide, deux
fichiers de même nom et un nom avec espace. Il ne signe rien et ne publie rien.
