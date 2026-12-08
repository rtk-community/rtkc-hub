# Frontal public du Hub de RTK Community (contrat des rovers, R12) : nginx officiel (modules stream et
# ssl_preread inclus) avec openssl (certificat provisoire avant Let's Encrypt).
FROM nginx:1.30-alpine
RUN apk add --no-cache openssl
COPY deploy/frontal/nginx.conf.template deploy/frontal/entrypoint.sh /opt/rtkc/
RUN chmod 0755 /opt/rtkc/entrypoint.sh
EXPOSE 80 443
ENTRYPOINT ["/opt/rtkc/entrypoint.sh"]
