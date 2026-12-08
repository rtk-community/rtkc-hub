# Règles du port C (`c_port/`)

Règles communes à tous les lots du port C. Le `README.md` dit, lot par lot, ce qui est porté et
comment le prouver.

## 1. Norme C

- C23, compilé sans aucun avertissement par gcc-14 et clang-18 :
  `-std=c23 -Wall -Wextra -Wpedantic -Werror` (`make normes`). POSIX.1-2008.
- Interdits : `constexpr`, `#embed`, `memset_explicit`, littéraux `0b…`.
- À utiliser : `[[nodiscard]]`, `ckd_*` (`<stdckdint.h>`) ; les secrets sont effacés par
  `OPENSSL_cleanse`.
- `-ffp-contract=off` : aucune fusion multiplication-addition, les flottants doivent être
  identiques au bit près à ceux du Rust.

## 2. Bibliothèques

- Calcul GNSS : libc et libm seulement.
- Bibliothèques permises, en tout : OpenSSL, libpq, zlib, jansson, libevent 2.1 (§ 3), et SQLite dans les limites
  du § 2 bis.

### 2 bis. Exception SQLite (décision du propriétaire du 27/11/2026, lot D)

- SQLite est permis **pour le GeoPackage d'`espace-rover/releve` seulement** (`couches.rs`,
  porté dans `rover/src/rl_couches.c`). Aucun autre module ne l'utilise ; on ne réécrit pas
  SQLite.
- Même version que celle que compile le Rust : rusqlite 0.41 « bundled », soit libsqlite3-sys
  0.39.1, SQLite 3.54.1. Le paquet du système (3.45.1) n'est pas utilisé.
- L'amalgamation est versionnée telle quelle dans `rover/tiers/sqlite/` (`sqlite3.c`,
  `sqlite3.h`, avec un `README.md` : version, origine, empreinte, domaine public).
- Elle est compilée comme code tiers : en-tête en `-isystem`, sans nos options `-Werror` ni
  `-Wpedantic`, avec les mêmes `-DSQLITE_*` que le `build.rs` de libsqlite3-sys 0.39.1 en mode
  « bundled ». `make normes` ne la vérifie pas : notre code, lui, reste en C23 sans aucun
  avertissement.

## 3. Réseau et entrées-sorties

- Réseau sur libevent 2.1 (une boucle, un fil) ; TLS par OpenSSL.
- Port série : termios POSIX ; au banc, une paire pseudo-terminal (`openpty`/`posix_openpt`).
- Aucune connexion extérieure : 127.0.0.1 et faux serveurs seulement.

## 4. Preuves

- Parité au bit près avec un oracle Rust séparé (`oracle*/`, espace de travail cargo vide,
  dépendances par chemin, `cargo build --offline --locked`) ; seule tolérance : un NaN calculé
  vaut un NaN. Nombre de cas donné par fonction.
- Bancs Rust/C sur 127.0.0.1 pour le réseau (octets émis, réponses, fichiers écrits).
- `make asan` propre (fuites comprises), valgrind échantillonné propre, libFuzzer (clang-18) sur
  chaque nouvelle entrée lue, sans plantage.
- Aucun fichier Rust modifié ; aucun secret, binaire, corpus ni `crash-*` dans Git (le code tiers
  du § 2 bis est la seule source étrangère versionnée).

## 5. Salle blanche

Ne pas lire les branches `cursor/*`, le code de vbsd, `patches/vbsd*`, `docs/vbs.md`,
`docs/variante/`, une note interne.

## 6. Dérogations

Un lot qui s'écarte de ces règles l'écrit dans son README, avec la raison, et l'écart est
ajouté ici.

### `c_port/caster/` (copie de travail du caster d'origine, mise aux normes sans changement de comportement)

Le caster d'origine (BSD 3 clauses) n'est pas un portage depuis le Rust : sa
référence est le caster lui-même (amont + `patches/caster/`), comparé par la suite d'essais
d'origine et par `c_port/caster/banc/`. D'où ces écarts, chacun justifié par « même
comportement » :

| Règle | Écart | Raison |
|---|---|---|
| § 2 (bibliothèques) | **json-c** (API JSON) et **libcyaml** (configuration YAML) gardées | dépendances éprouvées du caster d'origine ; les remplacer changerait le format exact des réponses JSON et la lecture de la configuration |
| § 1 (POSIX.1-2008) | `vasprintf` (POSIX.1-2024, glibc 2.1) déclarée seule dans `caster/posix2024.h`, avec son prototype POSIX.1-2024 et un contrôle de la version de la glibc | journaux et messages GELF du caster d'origine ; la glibc 2.39 n'a pas de mode POSIX.1-2024 et ne la déclare qu'en mode GNU |
| § 1 (POSIX.1-2008) | `realpath`, `strptime` (option XSI de POSIX.1-2008) déclarées une à une dans `caster/compat.h` | appelées par le caster d'origine (chemin de la configuration, dates) |
| § 1 | `strsep`, `daemon`, `vsyslog` (BSD 4.x, glibc et FreeBSD) déclarées dans `compat.h` | idem ; `strsep` garde les champs vides, ce que `strtok_r` ne fait pas |
| § 1 | `pthread_tryjoin_np` (GNU ; FreeBSD : `<pthread_np.h>`), déclarée dans `compat.h` | récupération sans attente des fils des tâches (jobs.c) |
| § 1 | `timersub`, `timercmp`, `M_PI` définis dans `compat.h` (mêmes définitions que la glibc) | macros BSD/XSI absentes en POSIX.1-2008 de base |
| § 1 | `<getopt.h>` inclus avant `<unistd.h>` (main.c) | en POSIX strict, la glibc remplace `getopt` par `__posix_getopt`, qui ne permute pas les arguments : la ligne de commande serait lue autrement |
| § 1 | `<linux/tcp.h>` pour `struct tcp_info` (api.c, sous `__linux__`) | la glibc ne la montre qu'en mode `_DEFAULT_SOURCE` ; mêmes champs, mêmes places |
| § 3 (réseau sur libevent) | appels et signaux du caster d'origine laissés tels quels (`signal(SIGPIPE, SIG_IGN)`, `evdns`, boucles et fils existants) | programme, pas bibliothèque ; aucun changement de comportement dans ce lot |
| § 1 (secrets effacés) | pas d'effacement des secrets ajouté | ce serait un changement de comportement (mémoire) ; noté en piste d'amélioration |
| § 4 (oracle Rust) | pas d'oracle Rust | l'oracle est le caster de référence lui-même ; voir `c_port/caster/banc/README.md` |
| § 4 (libFuzzer) | `fuzz_request` inclut `caster.c` (lié sans `caster.o`) | `caster_new` y est `static` ; inclure le fichier évite de modifier le caster pour l'essai |
