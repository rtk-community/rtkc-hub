# Open-Meteo

- Rôle : serveur météo local, facultatif et éteint au départ. Le hub l'interroge ; il n'est pas modifié.
- Version : `1.9.0@sha256:21cefce398ff1278df10818c66913846828c41b870bec068f132f9622e5263da`, écrite dans `docker-compose.yml`
- Licence : AGPL-3.0, lue le 29/12/2026 dans
  <https://github.com/open-meteo/open-meteo/blob/1.9.0/LICENSE>. Les données météo ont leurs propres
  conditions, dites dans `docs/exploitation/meteo-serveur-local.md`.
- Pourquoi pas dans `tiers/` : image officielle, données dans un volume.
