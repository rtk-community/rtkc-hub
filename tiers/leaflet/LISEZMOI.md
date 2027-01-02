# Leaflet

Carte de la page Carte du hub. Projet : <https://leafletjs.com>. Rien n'est chargé depuis un CDN.
Version : voir [`ORIGINE`](ORIGINE). Licence : [`LICENCE.md`](LICENCE.md).

Ses fichiers **ne sont pas dans le dépôt**. [`../bibliotheques.sh`](../bibliotheques.sh) les prend dans
l'archive officielle épinglée, vérifie l'empreinte de l'archive puis de chaque fichier, et les pose ;
`make`, `cargo`, la construction Docker et la CI le font d'eux-mêmes. À la main :

```bash
tiers/bibliotheques.sh leaflet
```

Posée dans `c/rtkc-hub/static/vendor/leaflet/` (ignoré par git).

**Changer de version** : écrire la version et l'empreinte de la nouvelle archive dans `ORIGINE`, refaire
`MANIFESTE.sha256`, puis reporter la version et les empreintes SRI dans `const LEAFLET = …` de
`c/rtkc-hub/static/index.html` (l'essai `scripts/test-hub-no-cdn.cjs` vérifie l'accord).

**L'enlever.** Retirer la carte des pages, puis ce dossier.
