# Frontal public du Hub de RTK Community (contrat des rovers, R12) : nginx officiel (modules stream et
# ssl_preread inclus) avec openssl (certificat provisoire avant Let's Encrypt).
# Image de base épinglée par empreinte (index multi-architecture), relevée le 22/12/2026 ;
# version lisible : nginx:1.30-alpine.
# Mise à jour : tools/images_epinglees.py (docs/images-epinglees.md).
FROM nginx:1.30-alpine@sha256:83cc137be6094da4a311e2882a048eb15d463ff06250f4c05dd611d27468bdce
RUN apk add --no-cache openssl
COPY deploy/frontal/nginx.conf.template deploy/frontal/entrypoint.sh /opt/rtkc/
RUN chmod 0755 /opt/rtkc/entrypoint.sh
EXPOSE 80 443
ENTRYPOINT ["/opt/rtkc/entrypoint.sh"]
