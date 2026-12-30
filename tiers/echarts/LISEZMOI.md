# Apache ECharts

Carte de couverture de l'écran VBS du hub. Projet : <https://echarts.apache.org>. Rien n'est chargé depuis un CDN.
Version : voir [`ORIGINE`](ORIGINE). Licence : [`LICENCE.md`](LICENCE.md).

Ses fichiers **ne sont pas dans le dépôt**. [`../bibliotheques.sh`](../bibliotheques.sh) les prend dans
l'archive officielle épinglée, vérifie l'empreinte de l'archive puis de chaque fichier, et les pose ;
`make`, `cargo`, la construction Docker et la CI le font d'eux-mêmes. À la main :

```bash
tiers/bibliotheques.sh echarts
```

Posée dans `crates/hub/static/vendor/echarts/` (ignoré par git). Seul le fichier officiel
`dist/echarts.min.js`, non modifié, est gardé, avec les licences ; celle de ZRender vient de l'archive
`zrender`, dont la version suit celle qu'ECharts embarque.

**Changer de version** : écrire la version et les empreintes des archives dans `ORIGINE`, refaire
`MANIFESTE.sha256`, puis reporter la version et l'empreinte SRI dans `const ECHARTS = …` de
`crates/hub/static/index.html` (l'essai `scripts/test-hub-no-cdn.cjs` vérifie l'accord).

**L'enlever.** Retirer la carte de couverture des pages, puis ce dossier.
