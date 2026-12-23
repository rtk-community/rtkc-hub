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
| `deploy/docker/vbsd.Dockerfile` (deux étapes) | `debian:trixie-slim` | même empreinte |
| `deploy/frontal/Dockerfile` | `nginx:1.30-alpine` | `sha256:83cc137be6094da4a311e2882a048eb15d463ff06250f4c05dd611d27468bdce` |
| `deploy/ginan/Dockerfile` (`ARG BASE`) | `ubuntu:24.04` | `sha256:541f4bc68ba6724c7bbf055e3f8e9fd1be134f690a5521a22e7904249ed82f09` |
| `scripts/capacite/hub-rust.Dockerfile` | `rust:1-slim-trixie`, `debian:trixie-slim` | `sha256:bdf548b9314415469f081d13981d641e7720fb716ca288af2006993cdf8fd819`, même empreinte Debian |
| `deploy/docker/caster.Dockerfile` | `debian:trixie-slim` | déjà épinglée (`sha256:8aa5a7bf…`, relevé antérieur, toujours servi par le registre) |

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

`python3 -I tools/images_epinglees.py compose` liste, pour information, les images des fichiers
docker-compose qui ne sont pas épinglées.

## Empreintes des artefacts d'une version publiée

À la publication d'une version (`tools/paquet/nouvelle-version.sh`, puis
`tools/paquet/journal-publication.py`), on écrit le fichier d'empreintes SHA-256 de tous les
artefacts publiés et on le publie à côté d'eux :

    python3 -I tools/paquet/journal-publication.py empreintes hub-1.0.1.tar.gz notes-hub-1.0.1.md canal.txt --sortie SHA256SUMS

Format de `sha256sum` (une ligne `<empreinte>  <nom>` par artefact, triée) ; on le vérifie avec
`sha256sum -c SHA256SUMS`. L'outil refuse une liste vide, un fichier absent ou vide, deux
artefacts de même nom et un nom avec espace. Rien n'est publié par l'outil.
