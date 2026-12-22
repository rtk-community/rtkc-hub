# Corrections SSR et Ginan : ce qui est demandé, ce qui est observé (hub C)

Critères gelés avant le code : `docs/hub-c/ssr-observe-criteres.md` (commit `db6be6c`).
Résultats bruts de la passe unique : `docs/hub-c/ssr-observe-resultats.json`.

## D. Âges des corrections SSR par constellation

### Le problème

Pour chaque source SSR, le hub ne gardait qu'un seul âge d'orbite et un seul âge d'horloge :
celui de la correction **la plus récente** (`min_age`, colonnes `age_orbit_s` et `age_clock_s` de
`ssr_source_state`, en parité avec le Rust). Une source dont 8 satellites sont frais et 4 périmés
depuis une minute affichait « horloge 1 s » : les satellites périmés étaient invisibles.

### Ce qui change

- Nouveau réglage `ssr:ages_detail` (table `settings`), **éteint par défaut**, réglé par
  l'administrateur : `GET`/`PUT /api/v1/ssr/ages/settings`. Chaque changement est écrit au journal
  de modération (`ssr_ages_on`, `ssr_ages_off` avec le nombre de lignes effacées) et au journal du
  hub. Éteindre efface tout ce qui a été relevé. Une valeur illisible vaut « éteint » et est
  signalée (`setting_unreadable`).
- Allumé, `mh-ssr` calcule toutes les 10 s (au même moment que l'état des sources), pour chaque
  source SSR lue, à partir de son magasin de corrections en mémoire :
  - par constellation (lettre du codec : G, R, E, C, J, S, I ; une constellation sans satellite
    n'apparaît pas) et au total : le nombre de satellites, le nombre de satellites **exploitables**
    (orbite et horloge présentes et pas plus vieilles que les seuils du moteur, 120 s et 60 s, bornes
    comprises), et pour l'orbite et l'horloge : `n`, médiane, p95 (rang ⌈0,95 n⌉), maximum, au
    dixième de seconde ;
  - le tout dans la table `ssr_source_ages` (migration 0183, une ligne par source), écrite
    seulement si le réglage est toujours allumé au moment de l'écriture.
- `GET /api/v1/ssr/ages` rend `{enabled, sources[…]}` (vide si éteint), avec l'âge du relevé.
- `GET /api/v1/ssr` ne change pas : mêmes clés, réglage allumé ou éteint ; `min_age` est gardé
  tel quel (parité avec le Rust, aucune comparaison retirée).
- Vigie, page « Corrections SSR », détail des sources (français et anglais) : l'ancien chiffre
  s'appelle désormais « âge de la correction la plus récente ». Réglage allumé, chaque source SSR
  montre « satellites exploitables 14 sur 18 », puis une ligne par constellation (« G 8/12 · horloge
  méd. 1,2 s · p95 81,2 s · max 81,2 s ») et les seuils ; une note dit si le réglage est allumé ou
  éteint (et, éteint, que le chiffre affiché peut cacher des satellites périmés) ; l'administrateur
  a le bouton pour allumer ou éteindre.

### Fichiers

`c/rtkc-hub/src/ssr_ages.c` (calcul pur, sans base), `src/ssr_service.c` (écriture par mh-ssr),
`src/routes_ssr_obs.c` (routes), `vigie/ssr.js`, `crates/hub/migrations/0183_ssr_ages.sql`.
Écart voulu déclaré au banc : `c/rtkc-hub/banc/ecarts_c.json` (table `ssr_source_ages`, ligne 183
de `_sqlx_migrations`).

Retour arrière : `DROP TABLE ssr_source_ages; DELETE FROM settings WHERE key = 'ssr:ages_detail';
DELETE FROM _sqlx_migrations WHERE version = 183;`

### Essais

- `make ssr-ages-unitaire` (D1) : `tests/test_ssr_ages.c` sous ASan/UBSan ; `make ssr-ages-valgrind`.
- `make essai-ssr-ages` (D2, D3) : `tools/essai_ssr_ages.py`, hub C et mh-ssr sous ASan contre une
  base jetable et un faux caster local (`tools/faux_ntrip_ssr.py`) qui sert des trames fabriquées
  par `build/ssr-fabrique` (codec du dépôt). Tout sur 127.0.0.1.
- D4 : `scripts/test-hub-vigie-calculs.cjs` (groupe « Calculs GNSS » de `tools/essai_vigie_ui.py`).
