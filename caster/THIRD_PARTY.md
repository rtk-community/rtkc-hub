# Code et bibliothèques de tiers

## Code emprunté

**Aucun emprunt.** Tout le code de ce dépôt est écrit pour lui (règles de salle blanche,
`AGENTS.md` § 1).

Les fichiers de `tests/donnees/` sont des configurations du projet RTK Community (dépôt principal :
`deploy/caster/` dont `blocklist` et `sourcetable.header`, banc `c_port/caster/banc/config/`,
`bench/vrs/repetition/`, scripts d'essai), copiées comme jeux d'essai, ou écrites ici
(`exemple-complet.yaml`). L'exemple de configuration livré avec l'ancien caster
n'est **pas** copié : il a servi à connaître les clés et leur sens, décrits avec nos mots dans
`docs/contrats/caster-yaml.md`. `deploy/caster/host.auth` n'est pas copié (il porte un
identifiant réel, même public).

Les jeux de `tests/donnees/fabriquees/` (tables de sources, fichiers de comptes, listes de
blocage, filtres de proxy, configurations) sont **écrits pour ce dépôt**, AGPL-3.0-or-later :
valeurs factices (hôtes en `.invalid`, adresses de documentation, mots de passe `mdp-essai-…`,
jetons `jeton-factice-…`), rien de repris d'un autre caster. Ils remplacent depuis la mission 42
les données d'essai de tiers qui étaient ici ; aucune donnée d'essai de tiers ne reste.

### Banc (code du projet)

`banc/` (`banc.py`, `normalisation.txt`, `scenarios/`, `config/`) est copié du dépôt principal
(`c_port/caster/banc/`) : **c'est notre propre code**, AGPL-3.0-or-later, pas du code de tiers
(seul ajout : `--commande-a`/`--commande-b`). Ses mots de passe sont factices et documentés
(`motdepasse-base1`…, `adminpw-banc` ; l'empreinte `$6$bancsel$…` est celle du mot de passe
factice `motdepasse-base2`). `banc/sondes/` est écrit pour ce dépôt.

## Bibliothèques liées

| Bibliothèque | Licence | Usage | Depuis |
|---|---|---|---|
| OpenSSL 3 (libcrypto) | Apache-2.0 | `OPENSSL_cleanse` (effacement des secrets) ; condensés SHA-256/SHA-512 et `CRYPTO_memcmp` pour les empreintes `$5$`/`$6$` | étapes 1 et 2 |
| jansson | MIT | lecture de `sourcetable-filter.json` | étape 2 |
| libevent 2.1 (`libevent_core` ; `libevent_extra` pour l'écriture ClickHouse) | BSD-3-Clause | boucle d'événements, écoutes, tampons des connexions (`bufferevent`, `evbuffer`) ; client HTTP (`evhttp`) et résolution de noms sans attente (`evdns`) vers ClickHouse (même paquet `libevent-dev`, aucune bibliothèque de plus : `AGENTS.md` § 1) | étape 3 ; `libevent_extra` : étape 7 |
| libxcrypt (`libcrypt`, paquet Ubuntu `libcrypt-dev` / `libcrypt1`, 4.4) | LGPL-2.1-or-later (liée dynamiquement) | `crypt_rn` pour vérifier les empreintes yescrypt (`$y$`) et bcrypt (`$2b$`) de `source.auth`, `host.auth` et du fichier des comptes des rovers ; accord du propriétaire du 28/11/2026 | après l'étape 4 |
| nats.c 3.15.0 (`libnats_static.a`, construite ici par `outils/nats.sh`) | Apache-2.0 | **`caster-nats` seulement** (jamais dans le binaire du caster) : connexion TLS au serveur NATS, reconnexion, publication. Source prise dans le dépôt d'origine `github.com/nats-io/nats.c`, étiquette `v3.15.0` (16/11/2026) clonée par git, commit `23f51ca6ee7daeec2536cdb38aeb702967baa17a` vérifié, puis empreinte SHA-256 du contenu `a822807b19b5962b958ff1d1b8adf104694e562d4ef600381abd30c48740f5ec` vérifiée avant usage ; construite statique, TLS seulement, **sans libsodium ni l'ancienne API streaming** (le paquet `libnats-dev` d'Ubuntu 24.04, en 3.7.0, les prend : non employé) ; options de durcissement du caster ; en-têtes en `-isystem`. Accord de principe du propriétaire du 29/11/2026 ; montée en 3.15.0 demandée par le propriétaire le 01/12/2026 | étape 5 |
| protobuf-c 1.4.1 (`libprotobuf-c`, paquet Ubuntu 24.04 `libprotobuf-c-dev` / `libprotobuf-c1`, version `1.4.1-1ubuntu4`, empreinte SHA-256 du paquet `.deb` de développement vérifiée par apt : `aee7e2ffce49f9c42cf832ebd2976d5535aeceede555b6e2221bffe7c001cefd`) | BSD-2-Clause (liée dynamiquement) | API d'administration en Protobuf (`docs/extensions/modules-externes.md` § 3) : lecture et écriture des messages. 1.4.1 corrige les défauts connus de son lecteur (CVE-2022-48468, CVE-2022-33070). En-têtes en `-isystem`. Fichiers C générés par `protoc-c` (paquet `protobuf-c-compiler` 1.4.1, outil de développement seulement, jamais demandé pour construire) : `src/api/genere/` (voir plus bas). Accord de principe du propriétaire du 29/11/2026 | étape 7 |
| WAMR 2.4.6 (WebAssembly Micro Runtime, `libiwasm.a`, construite ici par `outils/wamr.sh`) | Apache-2.0 WITH LLVM-exception (liée statiquement) | modules WebAssembly du caster (`docs/extensions/modules-externes.md` § 4 : règle d'accès des rovers, filtre RTCM d'une base), **éteints par défaut** : le moteur ne démarre que si une clé `wasm_*` est dans `caster.yaml`. Source prise dans le dépôt d'origine `github.com/bytecodealliance/wasm-micro-runtime`, étiquette `WAMR-2.4.6` (17/11/2026) clonée par git, commit `0fa421193212b3fb45c7f59ec53662cc2851fcc7` vérifié, puis empreinte SHA-256 du contenu `5f621161ad3c02beb47004c71085556814ccf83d511f8e81f1d057ae0881d129` vérifiée avant chaque construction (`banc/wasm/sources.sh`, la même liste que le banc). Options de `docs/extensions/wasm-moteur.md` § 5 : interprète seulement, compteur d'instructions, ni AOT ni JIT, ni libc ni WASI ni fils (aucun import possible ; le caster refuse en plus tout module qui en a un), `WAMR_DISABLE_HW_BOUND_CHECK=1`, `WAMR_BUILD_INVOKE_NATIVE_GENERAL=1` (pile non exécutable, vérifiée par `make test` et la CI), `WAMR_DISABLE_WRITE_GS_BASE=1`, et `WAMR_DISABLE_WAKEUP_BLOCKING_OP=1` (aucun gestionnaire de signal posé). **Source modifiée par un correctif à nous**, `outils/wamr-compteur.patch` (empreinte SHA-256 `886a8304b39ad3bb2b1c533228f086ad8121c4a3a0e9125bf050cfa394463646` vérifiée par `outils/wamr.sh`, appliqué sur une copie de la source vérifiée, jamais sur elle) : dans l'interprète rapide, `memory.fill`, `memory.copy` et `memory.init` coûtent 1 instruction par 64 octets (arrondi au-dessus) au compteur, retirées avant l'opération (`wasm-moteur.md` § 5) ; même licence que le fichier qu'il modifie. Compilée avec les options de durcissement du caster, hors de `make normes` ; en-têtes en `-isystem`. Choix du propriétaire du 04/12/2026 (`wasm-moteur.md` § 7) | étape 8 |

Admise par `AGENTS.md` § 1 et pas encore utilisée : zlib. SHA-crypt (`$5$`, `$6$`) reste écrit
ici (`src/acces/shacrypt.c`) d'après sa description publique : libxcrypt ne sert qu'aux formes
`$y$` et `$2b$`.

### Fichiers générés (pas écrits pour ce dépôt)

`src/api/genere/caster_admin.pb-c.c` et `.pb-c.h` sont produits par `protoc-c` (protobuf-c 1.4.1,
libprotoc 3.21.12, paquet Ubuntu `protobuf-c-compiler` 1.4.1-1ubuntu4) depuis
`proto/caster_admin.proto`, par `make protobuf`. Versionnés (décision de
`docs/extensions/modules-externes.md` § 3 : construire le caster ne demande aucun outil C++) ;
compilés à part, hors de `make normes`, avec les options de durcissement ; leurs en-têtes en
`-isystem`. Leur code est celui du générateur (BSD-2-Clause), sans ajout.

## Outils (non livrés dans le binaire)

Banc de choix du moteur WebAssembly (`banc/wasm/`, `make banc-wasm`, hors CI,
`docs/extensions/wasm-moteur.md`) : **ni lié au caster ni versionné**. `banc/wasm/sources.sh`
récupère dans `build/banc-wasm/sources/`, depuis leurs dépôts d'origine, WAMR 2.4.6
(`github.com/bytecodealliance/wasm-micro-runtime`, Apache-2.0 WITH LLVM-exception, commit
`0fa421193212b3fb45c7f59ec53662cc2851fcc7`, empreinte du contenu
`5f621161ad3c02beb47004c71085556814ccf83d511f8e81f1d057ae0881d129`) et wasm3 0.9.0
(`github.com/wasm3/wasm3`, MIT, commit `0cd38327f0c721e75172f4f1eeb55854dc0517af`, empreinte
`8120a5f1978e87ee11be7bf1255bbcbfebd5a00db912c0184cf9bdd6ec2e24ce`). Les modules d'essai
sont compilés pour wasm32 par clang-18 et `wasm-ld` (lld-18). Le moteur retenu (WAMR) a sa ligne
dans « Bibliothèques liées » ; sa source, pour le caster, est récupérée dans
`build/tiers/sources/` par le même script. Les modules d'essai du caster (`tests/wasm/`) sont
compilés de même (clang-18 `--target=wasm32 -mcpu=mvp`, `wasm-ld`), à chaque construction des
essais : aucun binaire WebAssembly n'est versionné.

gcc-14, clang-18 (dont libFuzzer et les sanitiseurs), valgrind, GNU make, Python 3 (banc,
essais du service et de charge), CMake et curl (construction de nats.c ; CMake aussi pour WAMR),
lld-18 (`wasm-ld`, modules WebAssembly d'essai), nats-server (paquet
Ubuntu, essais de `caster-nats` sur 127.0.0.1 seulement), `protoc-c` (paquet `protobuf-c-compiler`,
seulement pour refaire les fichiers générés : `make protobuf`).

Image Docker (`Dockerfile`, `docs/image.md`) : Debian 13 (`debian:trixie-slim`, empreinte figée
dans le Dockerfile), avec ses paquets `gcc-14`, `make`, `git`, `cmake`, `g++`, `patch` et les
paquets de développement des bibliothèques ci-dessus, dans l'étape de construction seulement.
L'image finale contient les paquets d'exécution de ces bibliothèques et, dans
`/usr/share/doc/caster/tiers/`, les licences de WAMR et de nats.c, liés statiquement.

Essais extérieurs (`essais/exterieurs/`, hors CI de chaque PR : une fois par semaine ou à la
main) : de vrais logiciels de rovers et de bases, employés **comme clients seulement** pour
essayer le caster en boîte noire sur 127.0.0.1, avec l'accord du propriétaire : d'après la mission des
essais extérieurs du 05/12/2026, « les outils libres (RTKLIB, BKG, pygnssutils) sont permis
comme clients », et le propriétaire a confirmé cet accord le 06/12/2026 pour ces trois outils
(« accord confirmé, écris-le dans THIRD_PARTY.md », en réponse à la question : « pouvez-vous
confirmer par écrit dans le dépôt l'emploi de RTKLIB, BKG et pygnssutils comme clients
d'essai ? »).
RTKLIB-EX (une variante de RTKLIB) et `curl` sont employés au même titre ; ils n'ont pas été
nommés un par un par le propriétaire. **Ni liés au caster ni versionnés ; leur code n'est pas lu et rien n'en
est copié** (`AGENTS.md` § 1). `essais/exterieurs/outils.sh` les récupère dans
`essais/exterieurs/.outils/` (ignoré par Git) : RTKLIB 2.4.2 p13 (`github.com/tomojitakasu/RTKLIB`,
BSD-2-Clause, commit `71db0ffa0d9735697c6adfd06fdf766d0e5ce807`), RTKLIB-EX 2.5.1
(`github.com/rtklibexplorer/RTKLIB`, BSD-2-Clause, commit
`38875383435046c3011d60811ee3749072ad72f2`), `ntripclient` 1.51 de BKG (copie publique
`github.com/nunojpg/ntripclient`, GPL-2.0-or-later, commit
`dcfb2cb3e6f31b7291a94e7f86379c78ffc0d44e`), pygnssutils 1.1.9, 1.2.9 et 1.3.2 (PyPI,
BSD-3-Clause, chacun dans son environnement Python) ; s'y ajoutent le paquet Ubuntu `rtklib`
(2.4.3 b34) et `curl`.
