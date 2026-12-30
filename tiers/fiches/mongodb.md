# MongoDB

- Rôle : base de travail de Ginan seulement (profil `ginan`, éteint au départ). Aucun port publié.
- Version : `mongo:7`, écrite dans `docker-compose.yml`
- Empreinte : pas encore imposée. Relevée le 29/12/2026 sur Docker Hub et son miroir `mirror.gcr.io` :
  `sha256:2e7d41a1f44c2298ee549ab9be485f1e09fc80864b39d55b2a738d7bd8651208`.
- Licence : **Server Side Public License, version 1 (SSPL)**, lue le 29/12/2026 dans
  <https://github.com/mongodb/mongo/blob/v7.0/LICENSE-Community.txt>. Elle demande, à qui offre MongoDB
  comme service à des tiers, de publier tout ce qui sert à rendre ce service (article 13). Ici, seul
  Ginan s'en sert, sur la machine de l'administrateur ; nous ne redistribuons pas l'image. Ce point est
  à faire relire par un juriste avant de mettre Ginan en avant dans une version publique.
- Pourquoi pas dans `tiers/` : image officielle, données dans un volume.
