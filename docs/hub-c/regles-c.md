# Hub en C — règles d'écriture

Ces règles s'appliquent à tout le code de `c/rtkc-hub/`. Elles sont la contrepartie du
langage : le C ne protège pas la mémoire, c'est à nous de le faire, et à l'outillage de le
vérifier. Une PR qui ne les respecte pas ne se fusionne pas.

## 0. Norme : C23 seul

Décision du propriétaire du 20 novembre 2026 (seconde décision du jour, qui remplace « C17 avec
protections C23 ») : **tout le hub en C23, sans compatibilité C17**.

- **Norme unique `-std=c23`** (variable `STD` du Makefile), compilateurs **gcc 14**
  (`/usr/bin/gcc-14` ; gcc 13 ne connaît que `c2x`) et **clang 18**. `make` emploie gcc-14 par
  défaut. `src/compat.h` refuse de compiler sous une norme plus ancienne (`#error`) ; gcc 14 annonce
  `__STDC_VERSION__ == 202000L` en `-std=c23`, clang 18 `202311L`.
- **`make normes`** compile **chaque** fichier C (serveur, essais, outils, cibles de fuzzing) avec
  gcc-14 puis clang-18, en `-std=c23 -Wall -Wextra -Wpedantic -Werror` (et les autres options
  d'avertissement) : 0 avertissement attendu dans les deux cas.
- **En-têtes des bibliothèques en `-isystem`** (libpq ; OpenSSL, libevent et jansson sont déjà
  dans les dossiers système) : si l'un d'eux déclenche `-Wpedantic`, on ne baisse jamais nos
  options, on l'inclut en `-isystem`.

**Sous-ensemble C23 commun aux deux compilateurs** (permis) :

| Élément | Emploi dans le hub |
|---|---|
| `nullptr` | **partout** à la place de `NULL` (le code de #276 a été converti) |
| `bool`, `true`, `false` | mots-clés : plus de `<stdbool.h>` |
| `typeof` | permis |
| `[[nodiscard]]` (macro `NODISCARD`) | **toute fonction qui rend une erreur** (et les prédicats purs) |
| `[[maybe_unused]]`, `[[fallthrough]]` | permis |
| `static_assert(expr)` sans message | permis |
| `<stdckdint.h>` : `ckd_add`, `ckd_sub`, `ckd_mul` | **directement**, pour toute longueur ou taille lue dans une requête (Content-Length, morceau, nombre JSON, tampons) : vrai si le calcul déborde |

**Interdits** (absents de l'un des outils de la machine) :

| Élément | Pourquoi | À la place |
|---|---|---|
| `constexpr` | absent de clang 18 | `enum` ou `#define` |
| `#embed` | absent de gcc 14 et clang 18 | fichier lu au démarrage, ou tableau produit par un outil |
| `memset_explicit` | absent de la glibc 2.39 (Ubuntu 24.04) | `mh_wipe(p, n)` (`OPENSSL_cleanse`) pour tout secret : mot de passe, clé, jeton, URL de la base |
| littéraux binaires `0b…` | clang 18 les signale en `-Wpedantic` (extension GNU) | hexadécimal |

- `(void)` ne fait pas taire `[[nodiscard]]` avec gcc : un résultat se **vérifie**, il ne
  s'ignore pas. Pour un tampon `mh_buf`, l'erreur est **collante** : les écritures
  (`mh_buf_put`, `mh_buf_putf`…) ne rendent rien, un échec pose `failed`, et on vérifie
  `mh_buf_failed()` (NODISCARD) une fois, avant de se servir du résultat. Même principe pour les
  en-têtes d'une réponse (`mh_resp_header`) : `mh_resp_serialize` refuse une réponse incomplète.
- `explicit_bzero` (extension glibc) n'est pas employé : `mh_wipe`.

## 0 bis. Bibliothèque système : POSIX.1-2008, réseau par libevent

Décision du propriétaire du 20 novembre 2026, commune à tout le port C.

- **`-D_POSIX_C_SOURCE=200809L`** (Makefile) à la place de `_GNU_SOURCE` : seules les interfaces
  de POSIX.1-2008 (et de C23) sont déclarées. Ce qui était employé et en sortait a été remplacé :

| Avant (extension) | Après | Où |
|---|---|---|
| `getrandom` (Linux/GNU) | `RAND_bytes` d'OpenSSL (déjà employé, alimenté par le noyau) | `src/auth.c` |
| `__builtin_popcount` | `stdc_count_ones` (C23, `<stdbit.h>`) | `src/config.c` |
| `memmem` (GNU) | boucle `memcmp` | `fuzz/fuzz_mail.c` |
| `strcasecmp`, `strncasecmp` sans `<strings.h>` | `<strings.h>` (POSIX) | `src/config.c`, `resp.c`, `router.c`, `serde.c` |

- **POSIX.1-2024 permis une à une**, quand la glibc les fournit, avec un commentaire à l'endroit
  de l'appel : `strlcpy`/`strlcat`, `accept4`, `pipe2`, `dup3`, `ppoll`, et les drapeaux
  `SOCK_CLOEXEC`/`SOCK_NONBLOCK` de `socket()` (employés : `src/mapi.c`, `src/mail.c`).
- **Extension GNU restante** : une seule, isolée dans `src/local_ctl.c` (`_GNU_SOURCE` en tête du fichier) : `SO_PEERCRED` et `struct ucred` (Linux), pour vérifier que le pair de la socket des contrôleurs locaux de l'hôte est le même utilisateur, comme `peer_cred()` du Rust (lot C). `MSG_NOSIGNAL` est dans POSIX.1-2008.
- **Seconde extension** (lot hubctl, 28/11/2026), isolée dans `src/storage_lease.c`
  (`_DEFAULT_SOURCE` en tête du fichier) : `flock(2)` (BSD, Linux), pour les baux de stockage
  (`crates/storage_lease.rs`). Le Rust et le contrôleur de stockage en Python (DatasetLease)
  prennent leurs baux avec `flock` ; les verrous `fcntl` de POSIX ne se voient pas d'un `flock` à
  l'autre : ils ne seraient pas compatibles. Les essais (`tests/test_hubctl.c`) l'emploient aussi.
  Toute nouvelle extension doit être justifiée ici et isolée dans un seul fichier.
- **Troisième emploi de `flock(2)`** (fenêtres de maintenance déclarées, 07/12/2026), isolé dans
  `src/fenetres.c` (`_DEFAULT_SOURCE` en tête du fichier) : le fichier `fenetres.jsonl` est aussi
  écrit par `deploy/maintenance-fenetre.sh`, qui le verrouille par `flock(1)` ; un verrou `fcntl`
  ne le verrait pas. Les essais (`tests/test_fenetres.c`) l'emploient aussi.
- **libevent pour toute entrée/sortie réseau** : serveur (`src/server.c`), clients sortants
  (API du caster : evhttp dans `src/mapi.c` ; SMTP : bufferevent dans `src/mail.c`, une boucle
  `event_base` par échange, tournée dans le fil de travail) et outils du banc écrits en C
  (`tools/faux_caster.c`, evhttp). Pas de `socket`/`connect`/`read` à la main hors de libevent.
  Seule exception : libpq, qui gère elle-même ses connexions à PostgreSQL. (Le banc lui-même,
  son client HTTP et son faux serveur SMTP, est en Python : outil d'essai, jamais livré.)

## 1. Le compilateur et les outils refusent

| Règle | Comment elle est vérifiée |
|---|---|
| C23, aucun avertissement, gcc 14 et clang 18 | `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wvla -Walloca -Wstrict-prototypes -Wformat=2 -Werror` (Makefile) ; `make normes` |
| Pas de fonction de chaîne sans borne | `#pragma GCC poison strcpy strcat sprintf vsprintf gets strtok` dans `src/mh_common.h`, inclus **en dernier** dans chaque `.c` |
| Pas de tableau de taille variable, pas d'`alloca` | `-Wvla -Walloca` |
| Durcissement des programmes | `-D_FORTIFY_SOURCE=2 -fstack-protector-strong -fPIE -pie -Wl,-z,relro,-z,now` |
| Essais sous assainisseurs | `make check` : AddressSanitizer + UndefinedBehaviorSanitizer, fuites comprises ; une erreur arrête tout |
| Le hub comparé au Rust tourne sous assainisseurs | le banc lance `build/mh-backoffice-san` ; un rapport ASan/UBSan/LSan dans son journal, ou un arrêt avec un code non nul, compte comme un écart |
| Fuzzing de chaque entrée réseau | `make fuzz` : une cible libFuzzer par entrée (`fuzz/fuzz_http.c` pour la requête HTTP entière) |
| SQL toujours littéral | `make sql-check` (dans `make check`) : libpq n'est appelée que dans `src/db.c` ; les routes passent par `mh_q(db, "SQL…", …)`, qui ne compile qu'avec un littéral de chaîne |
| Table des routes à jour | `make routes-check` (dans `make check`) : `src/routes_table.c` doit être celle que produit `tools/routes_rust.py` depuis le routeur Rust |

## 2. Tailles bornées

- **Toute donnée venue de l'extérieur est un couple (pointeur, longueur)** (`mh_slice`) : on ne
  suppose jamais un zéro final, et un octet nul au milieu est une donnée comme une autre.
- **Tout tampon qui grandit a un plafond** : `mh_buf` (`src/buf.h`) refuse d'écrire au-delà de
  son `max` et laisse le tampon intact. Le plafond se choisit à la création, d'après la limite
  du Rust (256 Kio pour un corps de requête, 8 Mio pour une réponse du caster…).
- **Limites du protocole reprises de hyper/axum** : 100 en-têtes, tête de 408 Kio, corps de
  256 Kio sauf les trois routes de dépôt (`MH_LIMIT_*` dans `src/routes.h`).
- **Rien n'est relu, rien n'est gardé pour un inconnu** (audit de décembre 2026) : une entrée
  qui arrive par morceaux se décode au fil de l'eau, avec un état (`mh_chunked`), jamais en
  reprenant le tampon depuis le début à chaque lecture (coût en carré de la taille) ; une limite
  se vérifie sur la valeur lue par l'analyseur, pas sur une seconde lecture du texte de l'en-tête ;
  un corps plus gros que la limite générale n'est lu qu'après le contrôle du compte
  (`mh_body_deferred`).
- **Toute addition ou multiplication de tailles externes est vérifiée** par `ckd_add` /
  `ckd_mul` (`<stdckdint.h>`), jamais après coup.
- Toute taille est un `size_t` ; les conversions vers un type plus petit sont explicites et
  précédées d'un contrôle de plage (`-Wconversion` les signale toutes).
- Pas de récursion sur une donnée externe sans profondeur maximale (JSON : jansson limite à
  2 048 niveaux).
- **Une seule lecture de chaque donnée de décision** (audit de décembre 2026) : le chemin d'une
  requête se lit par `mh_http_request_path` (jamais `req->path`, la cible brute, qui ne sert qu'au
  journal) ; deux lectures différentes de la même donnée, l'une pour router et l'autre pour
  autoriser, font un contournement.

## 3. Chaînes

- Écrire : `snprintf` (résultat vérifié s'il peut tronquer), `mh_buf_putf`, `memcpy` avec une
  longueur déjà bornée. Lire : `memchr`, `memcmp`, comparaisons sur tranches (`mh_slice_eq`,
  `mh_slice_ieq`).
- `strlen`, `strcmp`, `strchr` seulement sur des chaînes **dont on sait qu'elles sont terminées**
  (littéraux, configuration, résultats de libpq ou de jansson, `mh_buf.data`).
- Texte renvoyé au client ou écrit en base : de l'UTF-8 valide (`mh_utf8_valid`) ; jansson le
  vérifie aussi pour tout JSON produit.

## 4. Propriété de la mémoire

- **Chaque pointeur a un seul propriétaire**, écrit dans le commentaire de la structure ou de la
  fonction (« appartient à l'appelant, libérer avec … », « pointe dans … », « prend `v` »).
- Une fonction qui alloue pour l'appelant le dit dans son nom ou son commentaire
  (`mh_buf_steal`, `strdup`…) et donne la fonction qui libère.
- **Contexte de requête** : `mh_ctx` possède les paramètres décodés et la réponse ;
  `mh_ctx_free` libère tout à la fin de la requête. Une route ne garde jamais de pointeur vers
  le contexte, la requête ou un `PGresult` après son retour.
- `PGresult` : `PQclear` sur tous les chemins ; une connexion prêtée (`mh_db_acquire`) est rendue
  (`mh_db_release`) sur tous les chemins, et une transaction restée ouverte y est annulée.
- `json_t` : `mh_resp_json` **prend** la valeur (pas de `json_decref` après) ; les objets
  construits avec `json_pack("{s:o}")` prennent aussi leurs sous-valeurs.
- Entre fils : une connexion (`struct conn`) appartient au fil réseau ; un travail (`struct job`)
  au fil de travail tant qu'il est dans la file. Aucun autre état partagé modifiable, sauf sous
  verrou (groupe de connexions PostgreSQL, files).

## 5. Retour d'erreur systématique

- Toute fonction qui peut échouer le dit par sa valeur de retour (`0`/`-1`, `NULL`, `bool`),
  porte `NODISCARD`, et **tout appel est vérifié** : allocation, appel à libpq, OpenSSL,
  jansson, libevent ; écriture dans un `mh_buf` par son erreur collante (`mh_buf_failed`).
- **Une seule sortie de nettoyage** par fonction qui détient des ressources : `goto out;` (ou
  `fin:`), où tout est libéré dans l'ordre inverse.
- En cas d'erreur, la réponse au client suit le format du Rust (`mh_api_error`,
  `mh_station_error`) ; le détail technique va au journal (`mh_error`), jamais au client.

## 6. Secrets et journal

- Jamais dans le journal : mot de passe, jeton, cookie, en-tête `Authorization`, URL de la base
  (`DATABASE_URL` contient le mot de passe), `SMTP_URL`, corps de requête, **paramètres de
  requête** (position d'un rover, R10 ; `?token=`). Le journal ne montre que la méthode et le
  chemin, comme le `TraceLayer` du Rust.
- Les caractères de contrôle d'une valeur journalisée sont remplacés (`log.c`) : un client ne
  peut pas forger une ligne de journal.
- Secrets effacés après usage (`mh_wipe`) ; comparaisons de secrets à temps constant
  (`CRYPTO_memcmp`).
- Aucun secret dans Git, même d'essai : le banc tire ses mots de passe au hasard à chaque
  préparation et les garde hors du dépôt (`/var/tmp/hubc-banc`, droits 0600).

## 7. Équivalence avec le Rust

- **La version Rust est la référence.** Une route convertie reprend le SQL du Rust **mot pour
  mot** (mêmes requêtes, mêmes paramètres) et les mêmes messages.
- Une route n'est « équivalente prouvée » dans `docs/hub-c/suivi.md` que si le banc
  (`c/rtkc-hub/banc`) la passe avec **0 écart**, sur des scénarios qui couvrent ses cas
  d'erreur et pas seulement le cas nominal.
- Un écart voulu (« C plus strict ») est écrit dans `suivi.md` avec sa raison, et dans la liste
  de `docs/hub-c/architecture.md` (section 7).
- Chaque écart trouvé devient un scénario permanent du banc.
