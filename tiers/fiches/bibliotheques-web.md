# Bibliothèques des pages web

Leaflet, Apache ECharts et MapLibre GL JS. Leurs fichiers officiels, non modifiés, sont copiés dans
`crates/hub/static/vendor/`, avec leurs licences à côté.

- Rôle : cartes et graphiques. Le hub les envoie au navigateur ; il ne les lance pas.
- Version : `1.9.4`, écrite dans `crates/hub/static/index.html` (Leaflet)
- Version : `6.1.0`, écrite dans `crates/hub/static/index.html` (ECharts)
- Version : `6.23.0`, écrite dans `c/rtkc-hub/vigie/fond-carte.js` (MapLibre)
- Licences et empreintes : [`THIRD_PARTY.md`](../../THIRD_PARTY.md).
- Pourquoi pas dans `tiers/` : les pages doivent marcher sans internet, donc avec leur copie. Garder ces
  copies est **à confirmer par le propriétaire**. Leur dossier changera avec le retrait du Rust.
