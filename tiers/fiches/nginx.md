# nginx

- Rôle : entrée publique du hub (ports 443 et 80), profil `public`, facultatif.
- Version : `nginx:1.30-alpine@sha256:83cc137be6094da4a311e2882a048eb15d463ff06250f4c05dd611d27468bdce`, écrite dans `deploy/frontal/Dockerfile`
- Licence : texte BSD à deux clauses, lu le 29/12/2026 dans
  <https://github.com/nginx/nginx/blob/release-1.30.0/LICENSE>. Les autres paquets de l'image Alpine
  (dont OpenSSL) : non vérifié.
- Pourquoi pas dans `tiers/` : image officielle. Notre configuration reste dans `deploy/frontal/`.
