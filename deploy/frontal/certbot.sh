#!/bin/sh
# Certificat Let's Encrypt du frontal public (R12) : un certificat pour les deux noms
# (PUBLIC_NTRIP_NAME, PUBLIC_API_NAME), défi HTTP-01 servi par le frontal sur le port 80, puis
# renouvellement deux fois par jour (certbot ne renouvelle qu'à moins de 30 jours de l'échéance).
# Le frontal voit le nouveau certificat et recharge nginx de lui-même.
#
# ACME_EMAIL : adresse de contact chez Let's Encrypt (échéances, incidents). En la renseignant,
# l'exploitant accepte les conditions d'utilisation de Let's Encrypt.
set -eu
: "${PUBLIC_API_NAME:?}" "${PUBLIC_NTRIP_NAME:?}" "${ACME_EMAIL:?ACME_EMAIL manquant (contact Let\'s Encrypt)}"
WEBROOT="${ACME_ROOT:-/var/www/acme}"
STAGING=""
[ "${ACME_STAGING:-0}" = 1 ] && STAGING="--staging"
# Laisser au frontal le temps de démarrer et de servir le port 80.
sleep "${ACME_FIRST_DELAY_S:-20}"
# Noms couverts par le certificat en place (vide s'il n'y en a pas).
covers_both() {
  d=" $(printf '%s\n' "$details" | sed -n 's/^ *Domains: //p') "
  case "$d" in *" $PUBLIC_NTRIP_NAME "*) ;; *) return 1 ;; esac
  case "$d" in *" $PUBLIC_API_NAME "*) ;; *) return 1 ;; esac
}
while :; do
  details=$(certbot certificates --cert-name rtkc 2>/dev/null || :)
  renouveler=""
  if [ -z "$STAGING" ] && printf '%s\n' "$details" | grep -qw TEST_CERT; then
    renouveler=--force-renewal
  fi
  # Absent, ou ne couvrant plus les deux noms (nom changé dans .env) : demandé de nouveau sous le
  # même nom de certificat (--expand), le frontal le recharge de lui-même.
  if [ ! -s /etc/letsencrypt/live/rtkc/fullchain.pem ] || [ -n "$renouveler" ] || ! covers_both; then
    certbot certonly $renouveler --expand --webroot -w "$WEBROOT" --cert-name rtkc \
      -d "$PUBLIC_NTRIP_NAME" -d "$PUBLIC_API_NAME" \
      --email "$ACME_EMAIL" --agree-tos --no-eff-email --non-interactive $STAGING \
      || echo "certbot : obtention impossible (DNS vers ce serveur ? port 80 joignable ?) ; nouvel essai dans 1 h" >&2
    [ -s /etc/letsencrypt/live/rtkc/fullchain.pem ] || { sleep 3600; continue; }
  fi
  certbot renew --webroot -w "$WEBROOT" --non-interactive $STAGING || true
  sleep 43200
done
