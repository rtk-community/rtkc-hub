# SQLite 3.54.1 (code tiers, non modifié)

Seule bibliothèque de calcul ajoutée au port C, et pour une seule chose : les couches de
`espace-rover/releve` (`couches.rs`, projet GeoPackage), portées dans `rover/src/rl_couches.c`.
Voir `c_port/REGLES.md`.

| Fichier | Origine | SHA-256 |
|---|---|---|
| `sqlite3.c` | `libsqlite3-sys-0.39.1/sqlite3/sqlite3.c` (crates.io, celui que rusqlite 0.41 « bundled » compile) | `0c657666d819f261cc4007526ad57e1669de9949df7a8ea847aa284a2bf0ee52` |
| `sqlite3.h` | `libsqlite3-sys-0.39.1/sqlite3/sqlite3.h` | `d6c84557261893439b341d2e6c35187ae3ea24fbfd843ad94616f72d89242b8c` |

Version : `SQLITE_VERSION "3.54.1"` (`sqlite3.h`). Copiés tels quels depuis le registre cargo
(`~/.cargo/registry/src/index.crates.io-1949cf8c6b5b557f/libsqlite3-sys-0.39.1/sqlite3/`), la
même source que le Rust : le paquet SQLite du système (3.45.1) n'est pas utilisé.

Licence : domaine public (« The author disclaims copyright to this source code », en tête de
`sqlite3.c`).

Compilation (`c_port/rover/rover.mk`, `$(BUILD)/robj/sqlite3.o`) : code tiers, en-tête lu en
`-isystem`, sans nos options `-std=c23 -Wall -Wextra -Wpedantic -Werror` ni `-ffp-contract=off`,
avec les définitions du `build.rs` de libsqlite3-sys 0.39.1 en mode « bundled », pour le même
comportement :

```
-DSQLITE_CORE -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_ENABLE_API_ARMOR
-DSQLITE_ENABLE_COLUMN_METADATA -DSQLITE_ENABLE_DBSTAT_VTAB -DSQLITE_ENABLE_FTS3
-DSQLITE_ENABLE_FTS3_PARENTHESIS -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_JSON1
-DSQLITE_ENABLE_LOAD_EXTENSION=1 -DSQLITE_ENABLE_RTREE -DSQLITE_ENABLE_STAT4 -DSQLITE_SOUNDEX
-DSQLITE_THREADSAFE=1 -DSQLITE_USE_URI -DHAVE_USLEEP=1 -DHAVE_ISNAN
-D_POSIX_THREAD_SAFE_FUNCTIONS -DHAVE_LOCALTIME_R
```

Pour mettre à jour : recopier les deux fichiers de la version de libsqlite3-sys qu'utilise le
`Cargo.lock` d'espace-rover, mettre à jour ce tableau, reprendre les `-D` de son `build.rs`, puis
relancer l'oracle (`rl_couches`).
