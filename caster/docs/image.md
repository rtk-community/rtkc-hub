# Image Docker du caster

`Dockerfile` (à la racine) construit l'image du caster **depuis ce dépôt seul** : aucun fichier
d'un autre dépôt, aucun binaire construit ailleurs (`.dockerignore` ne laisse entrer que le
`Makefile`, `src/`, `proto/`, les licences et les trois scripts des bibliothèques téléchargées ;
la construction refuse un dossier `build/` dans le contexte).

```sh
docker build -t caster .     # construire
make image                   # construire, puis essayer l'image (tests/image.sh)
docker run --rm -v /chemin/de/la/configuration:/etc/caster:ro -p 2101:2101 caster
```

## Construction

- Départ : Debian 13 « trixie » (`debian:trixie-slim`), **figée par son empreinte** sha256 dans
  la ligne `ARG DEBIAN` du Dockerfile. Pour la monter : nouvelle empreinte dans cette ligne, puis
  `make image`.
- Compilateur : `gcc-14` de Debian 13 ; options durcies du `Makefile` (`-O2
  -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE -pie -Wl,-z,relro,-z,now`), les mêmes que
  `make` hors de l'image.
- Bibliothèques liées : OpenSSL 3, libevent 2.1, jansson, libxcrypt (`libcrypt`), protobuf-c ;
  ni libcyaml ni json-c.
- **WAMR 2.4.6** et **nats.c 3.15.0** sont téléchargés à la construction depuis leurs dépôts
  d'origine (github.com), à version figée : commit de l'étiquette vérifié, puis empreinte SHA-256
  du contenu vérifiée avant tout usage (`banc/wasm/sources.sh`, `outils/wamr.sh`,
  `outils/nats.sh`, décision D5 du 09/12/2026). Le correctif du compteur de WAMR
  (`outils/wamr-compteur.patch`) est vérifié par son empreinte puis appliqué. La construction
  demande donc un accès à github.com. Une empreinte fausse arrête la construction.
- `git`, `cmake`, `g++` et `patch` servent seulement à cela : ils restent dans l'étape de
  construction, pas dans l'image finale.
- Derrière un mandataire HTTPS qui a sa propre autorité de certification : secret de construction
  `autorite` (`docker build --secret id=autorite,src=FICHIER`). apt passe alors par HTTPS et git
  reconnaît cette autorité. Le secret n'est jamais écrit dans l'image.

## Contenu de l'image

- `/usr/local/sbin/caster` (point d'entrée), `caster-nats` et `caster-reprise` : rien d'autre
  dans `/usr/local/bin` ni `/usr/local/sbin`.
- Configuration attendue par défaut : `/etc/caster/caster.yaml` (commande
  `-c /etc/caster/caster.yaml`, à remplacer au besoin). Port exposé : 2101.
- Compte `caster` (uid 10001), jamais root.
- `/usr/share/doc/caster/` : `LICENSE`, `THIRD_PARTY.md`, licences de WAMR et de nats.c
  (`tiers/LICENSE.wamr`, `tiers/LICENSE.nats.c`) et témoins de vérification
  (`tiers/wamr.verifie`, `tiers/nats.version` : version et empreintes vérifiées).

## Essai (`make image`, CI)

`tests/image.sh` construit l'image puis vérifie :

1. l'image Debian de départ porte l'empreinte figée (un miroir est admis avec
   `IMAGE_DEBIAN=…@sha256:…`, s'il porte la même) ;
2. la construction réussit ;
3. les empreintes de WAMR et de nats.c écrites dans l'image sont celles figées dans
   `banc/wasm/sources.sh` et `outils/nats.sh` ;
4. les trois programmes seulement, `--version` de chacun, bibliothèques toutes présentes
   (`ldd`), licences, compte autre que root, ni libcyaml ni json-c ;
5. durcissement de chaque binaire (lu par `readelf`) : PIE, RELRO, liaison immédiate, pile non
   exécutable, protection de pile, FORTIFY ;
6. le caster de l'image sert sa table des sources sur 127.0.0.1, dans un conteneur sans réseau.

Variables : `IMAGE` (nom, défaut `caster:essai`), `IMAGE_DEBIAN`, `IMAGE_RESEAU` (réseau de la
construction, par exemple `host`), `IMAGE_AUTORITE` (fichier passé comme secret `autorite`).

Défauts provoqués, tous vus par l'essai (PR de l'étape 6) : image de départ sans empreinte,
bibliothèque d'exécution absente, binaires liés sans `-z now`, image lancée en root, programme
en plus dans l'image, empreinte de nats.c fausse ; sans `git`, `cmake`, `g++` ni `patch`, la
construction échoue.

## Hors de ce dépôt

L'image du Hub (Compose, image arm64 nocturne, point d'entrée du Hub) est l'étape 11 du
découplage, dans le dépôt du Hub. Cette image-ci ne contient aucun script du Hub.
