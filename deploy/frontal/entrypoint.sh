#!/bin/sh
# Frontal public du Hub de RTK Community (R12) : produit nginx.conf depuis le modèle, démarre nginx, puis
# recharge la configuration quand le certificat Let's Encrypt apparaît ou est renouvelé.
#
# Tant que le certificat n'existe pas (premier démarrage, avant le premier passage de certbot), un
# certificat autosigné provisoire est servi : nginx démarre et répond aux défis ACME sur le port 80.
#
#   entrypoint.sh          démarrage (conteneur)
#   entrypoint.sh render   produit seulement la configuration et la vérifie (nginx -t) ; essais
set -eu

: "${PUBLIC_API_NAME:?PUBLIC_API_NAME manquant (nom DNS de l'API des rovers)}"
: "${PUBLIC_NTRIP_NAME:?PUBLIC_NTRIP_NAME manquant (nom DNS du NTRIP en TLS)}"
case "$PUBLIC_API_NAME$PUBLIC_NTRIP_NAME" in
  *[!A-Za-z0-9.-]*) echo "frontal : nom DNS invalide" >&2; exit 2 ;;
esac
[ "$PUBLIC_API_NAME" != "$PUBLIC_NTRIP_NAME" ] || {
  echo "frontal : PUBLIC_API_NAME et PUBLIC_NTRIP_NAME doivent différer (aiguillage par le nom)" >&2; exit 2; }

TEMPLATE="${FRONTAL_TEMPLATE:-/opt/rtkc/nginx.conf.template}"
RUN="${FRONTAL_RUN_DIR:-/var/cache/frontal}"
LE_DIR="${LE_DIR:-/etc/letsencrypt}"
CERT_NAME="${CERT_NAME:-rtkc}"
export FRONTAL_RUN_DIR="$RUN"
export NGINX_LOAD_STREAM="${NGINX_LOAD_STREAM:-}"
export LISTEN_HTTPS="${LISTEN_HTTPS:-443}"
export LISTEN_HTTP="${LISTEN_HTTP:-80}"
# Un flux TLS passe par l'aiguillage puis par le serveur interne.
# Le plafond est commun aux processus. Les places nginx sont comptées par processus.
entier() {
  case "$2" in
    ''|0*|*[!0-9]*|??????*) echo "frontal : $1 doit être un entier de $3 à $4" >&2; exit 2 ;;
  esac
  if [ "$2" -lt "$3" ] || [ "$2" -gt "$4" ]; then
    echo "frontal : $1 doit être un entier de $3 à $4" >&2
    exit 2
  fi
}
export HUB_FRONTAL_CONNECTIONS="${HUB_FRONTAL_CONNECTIONS:-4096}"
export HUB_FRONTAL_CPUS="${HUB_FRONTAL_CPUS:-1}"
entier HUB_FRONTAL_CONNECTIONS "$HUB_FRONTAL_CONNECTIONS" 256 65472
entier HUB_FRONTAL_CPUS "$HUB_FRONTAL_CPUS" 1 64
export HUB_FRONTAL_WEB="${HUB_FRONTAL_WEB:-$((HUB_FRONTAL_CONNECTIONS / 16))}"
entier HUB_FRONTAL_WEB "$HUB_FRONTAL_WEB" 1 "$((HUB_FRONTAL_CONNECTIONS / 12))"
limite=$(ulimit -n)
minimum=$((HUB_FRONTAL_CONNECTIONS + 64))
if [ "$limite" != unlimited ] && [ "$limite" -lt "$minimum" ]; then
  echo "frontal : limite de fichiers ouverts (nofile) de $limite, minimum $minimum par processus" >&2
  exit 2
fi
export INNER_HTTP_PORT="${INNER_HTTP_PORT:-8081}"
export INNER_API_PORT="${INNER_API_PORT:-8443}"
export INNER_NTRIP_PORT="${INNER_NTRIP_PORT:-8444}"
export ACME_ROOT="${ACME_ROOT:-/var/www/acme}"
export CASTER_UPSTREAM="${CASTER_UPSTREAM:-caster:2101}"
export BACKOFFICE_UPSTREAM="${BACKOFFICE_UPSTREAM:-http://backoffice:8080}"
export PUBLIC_API_NAME PUBLIC_NTRIP_NAME
mkdir -p "$RUN" "$ACME_ROOT"

live="$LE_DIR/live/$CERT_NAME"
cert_state() { # empreinte du certificat servi (vide s'il n'y a pas encore de vrai certificat)
  [ -s "$live/fullchain.pem" ] && [ -s "$live/privkey.pem" ] && cksum < "$live/fullchain.pem" || true
}

render() {
  if [ -s "$live/fullchain.pem" ] && [ -s "$live/privkey.pem" ]; then
    export CERT_FILE="$live/fullchain.pem" KEY_FILE="$live/privkey.pem"
  else
    if [ ! -s "$RUN/provisoire.pem" ]; then
      openssl req -x509 -newkey rsa:2048 -nodes -days 7 -subj "/CN=$PUBLIC_API_NAME" \
        -keyout "$RUN/provisoire.key" -out "$RUN/provisoire.pem" >/dev/null 2>&1
      chmod 600 "$RUN/provisoire.key"
    fi
    export CERT_FILE="$RUN/provisoire.pem" KEY_FILE="$RUN/provisoire.key"
    echo "frontal : certificat Let's Encrypt absent, certificat provisoire autosigné" >&2
  fi
  # Seules nos variables sont remplacées : les variables de nginx ($host…) restent.
  envsubst '${HUB_FRONTAL_CONNECTIONS} ${HUB_FRONTAL_CPUS} ${HUB_FRONTAL_WEB} ${INNER_HTTP_PORT} ${NGINX_LOAD_STREAM} ${FRONTAL_RUN_DIR} ${PUBLIC_API_NAME} ${INNER_API_PORT} ${INNER_NTRIP_PORT} ${LISTEN_HTTPS} ${LISTEN_HTTP} ${CERT_FILE} ${KEY_FILE} ${CASTER_UPSTREAM} ${BACKOFFICE_UPSTREAM} ${ACME_ROOT}' \
    < "$TEMPLATE" > "$RUN/nginx.conf.new"
  # Contrôle explicite : appelée dans un « if », la fonction ne s'arrête pas sur « set -e », et
  # une configuration refusée aurait remplacé la bonne.
  if ! nginx -t -q -c "$RUN/nginx.conf.new"; then
    rm -f "$RUN/nginx.conf.new"
    echo "frontal : nouvelle configuration refusée par nginx -t, l'actuelle est gardée" >&2
    return 1
  fi
  mv -f "$RUN/nginx.conf.new" "$RUN/nginx.conf"
}

render
[ "${1:-}" = render ] && { echo "frontal : configuration vérifiée ($RUN/nginx.conf)"; exit 0; }

nginx -c "$RUN/nginx.conf" -g 'daemon off;' &
NGINX=$!
trap 'kill -TERM $NGINX 2>/dev/null; wait $NGINX; exit 0' TERM INT
last="$(cert_state)"
while kill -0 "$NGINX" 2>/dev/null; do
  sleep "${FRONTAL_CHECK_S:-300}" & wait $! || true
  now="$(cert_state)"
  if [ "$now" != "$last" ]; then
    # « last » ne suit qu'un rechargement réussi : un échec est retenté au passage suivant.
    if render && nginx -c "$RUN/nginx.conf" -s reload; then
      echo "frontal : certificat pris en compte" >&2
      last="$now"
    else
      echo "frontal : certificat nouveau non pris en compte, nouvel essai dans ${FRONTAL_CHECK_S:-300} s" >&2
    fi
  fi
done
wait "$NGINX"
