# Apache ECharts embarqué

Bibliothèque de la carte de couverture de l'écran VBS du hub. Rien n'est chargé depuis un CDN.

| | |
|---|---|
| Version | 6.1.0 (publiée le 19/05/2026) |
| Origine | paquet npm `echarts`, https://registry.npmjs.org/echarts/-/echarts-6.1.0.tgz, fichier `package/dist/echarts.min.js` non modifié |
| Empreinte du paquet (npm) | `sha512-q0yaFPggC9FUdsWH4blavRWFmxdrIodbkoKNAjJudAI6CA9gNPxHtV2RcZNEepZVlk4yvBYkOkbk6HIVpIyHZA==` (vérifiée au téléchargement) |
| SHA-256 de `echarts.min.js` | `b66b25aeb4df84e33199dc21694014d336d222cbd9deb0e5a7c14bd6aa0d0fd0` (SRI `sha256-tmslrrTfhOMxmdwhaUAU0zbSIsvZ3rDlp8FL1qoND9A=`, vérifiée par la page et par `scripts/test-hub-no-cdn.cjs`) |
| Licences | `LICENSE` (Apache-2.0, avec la liste des sous-composants), `NOTICE` ; `LICENSE-d3` (BSD-3-Clause, tiré du paquet) ; `LICENSE-zrender` (BSD-3-Clause, paquet npm `zrender` 6.1.0, `sha512-oEGMDB6p…s67xYQ==`). tslib, aussi compris dans le fichier, est sous 0BSD (aucune obligation). |

Mise à jour : télécharger le paquet, vérifier son empreinte `dist.integrity` sur le registre npm,
copier `dist/echarts.min.js` et les licences, puis reporter la version et l'empreinte SRI dans
`const ECHARTS = …` de `crates/hub/static/index.html` (l'essai `scripts/test-hub-no-cdn.cjs` vérifie
l'accord).
