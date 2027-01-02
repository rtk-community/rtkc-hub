# MapLibre GL JS

Fond de carte OpenFreeMap des cartes de Vigie (`c/rtkc-hub/vigie/fond-carte.js`), seulement quand
l'administrateur allume le réglage (éteint par défaut). Projet : <https://maplibre.org>.
Version : voir [`ORIGINE`](ORIGINE). Licence : [`LICENCE.md`](LICENCE.md).

Ses fichiers **ne sont pas dans le dépôt**. [`../bibliotheques.sh`](../bibliotheques.sh) les prend dans
l'archive officielle épinglée, vérifie l'empreinte de l'archive puis de chaque fichier, et les pose ;
`make`, `cargo`, la construction Docker et la CI le font d'eux-mêmes. À la main :

```bash
tiers/bibliotheques.sh maplibre
```

Posée dans `c/rtkc-hub/static/vendor/maplibre/` (ignoré par git) et servie par le hub C à
`/vendor/maplibre/` (liste fermée de `c/rtkc-hub/src/statics_carte.c`). Les deux fichiers `.mjs` gardent
leur commentaire final `sourceMappingURL` : les cartes de sources ne sont pas livrées.

**Changer de version** : écrire la version et l'empreinte de l'archive dans `ORIGINE`, refaire
`MANIFESTE.sha256`, puis reporter la version dans `MAPLIBRE_VERSION` de `c/rtkc-hub/vigie/fond-carte.js`
et l'empreinte de `maplibre-gl.mjs` dans `tests/test_carte.c` et `tools/essai_fond_carte.py`.

**L'enlever.** Retirer le réglage « Fond de carte OpenFreeMap », puis ce dossier.
