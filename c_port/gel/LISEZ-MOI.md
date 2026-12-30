# Vérifier le codec, le moteur et gnss-vrs sans Rust

Depuis `c_port`, exécuter une fois `make preparer-preuves` avec les oracles disponibles.
Conserver les deux fichiers `build/gel/*.entrees.gz` **hors de l'arbre de compilation**
avant de nettoyer ou de retirer Rust. La préparation vérifie les trois corpus Rust
avant d'en extraire les entrées du moteur et de gnss-vrs. Elle ne modifie aucune
somme de référence. Les fichiers contiennent le nom, l'entrée et une colonne vide.
Sans copie des entrées, il faudra reprendre les oracles au commit public `987e31cd`.
Le codec régénère ses entrées en C à chaque exécution.

Sur une copie sans Rust, avec un compilateur C23, make, libevent et Python 3, lancer

```sh
make preuves-codec
make GEL_ENTREES=/chemin/des/entrees preuves-moteur
make GEL_ENTREES=/chemin/des/entrees falsifier-preuves
```

La deuxième commande exige les trois corpus. Chaque programme recalcule toutes les
sorties du C. Le contrôle porte sur les entrées **et** les sorties SHA-256 par fonction,
les blocs de 256 cas (préfixes de 64 bits), le nombre et l'ordre des cas, la taille et la
somme du fichier complet. Le banc refuse aussi un cas non calculé ou un contrôle C en
échec. Prévoir plusieurs Gio libres pour les fichiers temporaires.

La troisième commande vérifie d'abord le témoin puis modifie, dans un répertoire
temporaire, l'aplatissement de l'ellipsoïde, l'origine de l'année décimale et un poids
de la géométrie VRS, séparément. Chaque faute doit produire un écart sur le corpus
correspondant. Une compilation manquée ne valide aucune contre-épreuve.

Les relevés suivent les conventions SSR du Rust. Le C suit depuis la norme IGS SSR 1.00 : les programmes comparés
sont construits dans `build/conventions`, une copie de `c_port` à laquelle s'applique la partie `c_port` de
`c/rtkc-hub/tests/conventions-ssr-rust.patch` (`tools/preuves_conventions.sh`). La préparation emploie les sorties
brutes des oracles, sans la mise à la norme de `make corpus`. Si le code visé par le correctif change, la preuve
s'arrête : il faut mettre le correctif à jour, jamais les sommes.

## Origine des sommes

Les fichiers à la racine de ce dossier conservent les sommes du 16 décembre 2026.
La dernière ligne de chaque fichier `*.sommes.tsv` donne le total exact et son SHA-256.
Le codec reste identique (296 880 cas, 82 fonctions). Pour le moteur (298 611 cas,
111 fonctions) et gnss-vrs (36 446 cas, 22 fonctions), `public/` contient séparément les
références obtenues avec `make corpus` au commit `987e31cd` et rustc 1.100.0.

Les changements de libellés sont voulus et présents dès le premier commit public
`121d2690`. La comparaison des deux séries donne la liste exhaustive suivante.

| Fonctions | Colonnes modifiées | Origine |
| --- | --- | --- |
| `rinexqc` | entrée | agence du jeu RINEX |
| `pr_obs_write` | sortie | programme du fichier RINEX |
| `pr_obs`, `pr_nav`, `pr_nav_sbas`, `pr_sp3` | entrée et sortie | identification des produits |
| `crx_roundtrip`, `crx_stream`, `crx_writer` | entrée et sortie | en-têtes RINEX réutilisés pour la compression |
| `gv_trames_station`, `gv_tuiles` | sortie | désignation VRS et tuiles |
| `gv_etat_json` | entrée et sortie | nom de schéma du service |
| `gv_etat_maillage`, `gv_etat_rovers` | sortie | nom de schéma du service |

Pour isoler la cause, une copie temporaire des oracles a repris uniquement les libellés
antérieurs dans `oracle-engine/src/rinexqc.rs`, `gnss-engine/src/products.rs`,
`oracle-vrs/src/main.rs`, `gnss-vrs/src/etat_service.rs` et `gnss-vrs/src/tuiles/service.rs`.
Les trois SHA-256 complets du 16 décembre ont été retrouvés. Aucun remplacement de
texte n'intervient dans le contrôle du C.

Ces preuves portent sur les corpus des fonctions. Les bancs de commandes, de réseau
et de répétition restent distincts et comparent les deux exécutables avec Rust.
