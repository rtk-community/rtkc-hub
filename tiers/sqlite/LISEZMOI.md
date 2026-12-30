# SQLite

Couches GeoPackage d'`espace-rover/releve`, portées dans `c_port/rover/src/rl_couches.c`, et rien d'autre
(exception de `c_port/REGLES.md` § 2 bis). Projet : <https://sqlite.org>. SQLite 3.54.1.
Version : voir [`ORIGINE`](ORIGINE). Licence : [`LICENCE.md`](LICENCE.md).

Ses fichiers **ne sont pas dans le dépôt**. [`../bibliotheques.sh`](../bibliotheques.sh) les prend dans
l'archive officielle épinglée, vérifie l'empreinte de l'archive puis de chaque fichier, et les pose ;
`make`, `cargo`, la construction Docker et la CI le font d'eux-mêmes. À la main :

```bash
tiers/bibliotheques.sh sqlite
```

L'archive est la crate `libsqlite3-sys` 0.39.1, celle que compile rusqlite 0.41 « bundled » (son
empreinte est aussi dans `espace-rover/Cargo.lock`) : même source que le Rust, pas le paquet du système.
Posée dans `tiers/sources/sqlite/`. `c_port/rover/rover.mk` la compile comme code tiers : en-tête lu en
`-isystem`, sans nos options `-Werror` ni `-Wpedantic`, avec les `-DSQLITE_*` du `build.rs` de
libsqlite3-sys en mode « bundled ».

**Changer de version** : suivre le `Cargo.lock` d'espace-rover, écrire la nouvelle archive et son
empreinte dans `ORIGINE`, refaire `MANIFESTE.sha256`, reprendre les `-D` de son `build.rs`, puis relancer
l'oracle (`rl_couches`).

**L'enlever.** Retirer les couches GeoPackage de releve, puis ce dossier.
