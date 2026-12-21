# MapLibre GL JS embarqué

Bibliothèque du fond de carte OpenFreeMap des cartes de Vigie (`c/rtkc-hub/vigie/fond-carte.js`),
utilisée seulement quand l'administrateur allume le réglage « Fond de carte OpenFreeMap » (éteint par
défaut, Vigie › Système › Données). Rien n'est chargé depuis un CDN : le hub C sert ces fichiers à
`/vendor/maplibre/` (liste fermée de `c/rtkc-hub/src/statics_carte.c`).

| | |
|---|---|
| Version | 6.23.0 |
| Origine | paquet npm `maplibre-gl`, https://registry.npmjs.org/maplibre-gl/-/maplibre-gl-6.23.0.tgz, fichiers `package/dist/maplibre-gl.mjs`, `package/dist/maplibre-gl-worker.mjs`, `package/dist/maplibre-gl.css` et `package/LICENSE.txt`, non modifiés |
| Empreinte du paquet (npm) | `sha512-/kOeMwJjW2AcxMjN6N2ygvE2XtsesllucSF+SdWKwX6s4eqVKYWCvin4auSTckbzcUuJ4EqJjv/194duoxFtLw==` (vérifiée au téléchargement) |
| SHA-256 de `maplibre-gl.mjs` | `1ce86186e195e19e7c85ca7245183b3d939bd41d393b2345ba77361ddee72361` (vérifiée par `tests/test_carte.c` et `tools/essai_fond_carte.py`) |
| SHA-256 de `maplibre-gl-worker.mjs` | `a91089b307ec3905be56540fae3468c0ac9e75e603c117d87219424a829922c9` |
| SHA-256 de `maplibre-gl.css` | `667ab640451f2e187511a5ae67485c15f7c62dce7b47a0fa28447d67b4859799` |
| Licence | `LICENSE.txt` (BSD-3-Clause ; reprend aussi la licence de Mapbox GL JS, BSD-3-Clause, dont MapLibre est issu) |

Les deux fichiers `.mjs` gardent leur commentaire final `sourceMappingURL` : les cartes de sources ne
sont pas livrées, le navigateur ne les demande qu'avec les outils de développement ouverts (404).

Mise à jour : télécharger le paquet, vérifier son empreinte `dist.integrity` sur le registre npm,
copier les quatre fichiers, puis reporter la version dans `MAPLIBRE_VERSION` de
`c/rtkc-hub/vigie/fond-carte.js` et l'empreinte de `maplibre-gl.mjs` dans `tests/test_carte.c` et
`tools/essai_fond_carte.py` (suivie par la veille, `scripts/veille-outils.toml`).
