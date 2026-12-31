# Open-Meteo

- Rôle : serveur météo local, facultatif et éteint au départ. Le hub l'interroge ; il n'est pas modifié.
- Version : `1.10.1@sha256:580d1da37525a0878fc9a9e6188c75a96523f109d1834886ff7d94e6f56b5d54`, écrite dans `docker-compose.yml`
- Licence : AGPL-3.0, lue le 29/12/2026 dans
  <https://github.com/open-meteo/open-meteo/blob/1.10.1/LICENSE>. Les données météo ont leurs propres
  conditions, dites dans `docs/exploitation/meteo-serveur-local.md`.
- Pourquoi pas dans `tiers/` : image officielle, données dans un volume.
