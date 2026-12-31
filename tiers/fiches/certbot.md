# certbot

- Rôle : certificat Let's Encrypt de l'entrée publique, profil `public`, facultatif.
- Version : `certbot/certbot:v5.12.1`, écrite dans `docker-compose.yml`
- Empreinte : pas encore imposée. Relevée le 29/12/2026 sur Docker Hub :
  `sha256:dcbbd3a80e18b7f36b2c901ccacf48902a6403feab191f8cc9807a106bd0b52c`.
- Licence : Apache-2.0, lue le 29/12/2026 dans
  <https://github.com/certbot/certbot/blob/v5.12.1/LICENSE.txt> ; son module nginx reprend du code sous
  licence MIT, dit le même fichier.
- Pourquoi pas dans `tiers/` : image officielle, appelée par notre script `deploy/frontal/certbot.sh`.
