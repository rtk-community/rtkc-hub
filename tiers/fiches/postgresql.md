# PostgreSQL

- Rôle : base de données du hub et sauvegarde quotidienne (`pg_dump`). Indispensable.
- Version : `postgres:19`, écrite dans `docker-compose.yml`
- Empreinte : pas encore imposée. Relevée le 29/12/2026 sur Docker Hub et son miroir `mirror.gcr.io` :
  `sha256:a3b48114862b375a73475637947e96ac529f8833eb805f85e9b3c7257e5f03e8`.
- Licence : PostgreSQL License, lue le 29/12/2026 dans le fichier `COPYRIGHT` des sources
  (<https://github.com/postgres/postgres/blob/REL_19_STABLE/COPYRIGHT>).
- Pourquoi pas dans `tiers/` : image officielle. Docker garde le programme, et les données sont dans un
  volume déjà en service.
