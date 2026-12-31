#!/usr/bin/env bash
# Restauration d'une sauvegarde : ./deploy/restore.sh backups/hub-AAAAMMJJ-HHMM.sql.gz
#
# Audit du 8/11 : le fichier est vérifié avant toute suppression, la base actuelle est d'abord
# copiée, tous les services qui tiennent des connexions sont arrêtés (sinon DROP DATABASE est
# refusé et le hub restait arrêté) et relancés quoi qu'il arrive, et la moindre erreur SQL arrête
# la restauration (une copie corrompue donnait une base partielle « restaurée »).
#
# Issue #125 : la sauvegarde est d'abord rechargée en entier dans une base provisoire
# (hub_restauration), à côté de la base en service. Si une seule instruction échoue, la base
# provisoire est supprimée et la base en service n'a pas été touchée. Sinon les deux bases sont
# échangées d'un seul geste (renommages dans une transaction) : le hub n'est arrêté que le temps
# de l'échange, plus pendant tout le rechargement. Il faut de la place pour les deux bases à la
# fois ; un disque plein pendant le rechargement fait échouer celui-ci, sans rien changer.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
F="${1:?usage : restore.sh <fichier.sql.gz>}"
[ -f "$F" ] || { echo "fichier introuvable : $F" >&2; exit 1; }
gzip -t "$F" || { echo "copie illisible (gzip) : $F" >&2; exit 1; }
gunzip -c "$F" | tail -n 5 | grep -q 'PostgreSQL database dump complete' \
  || { echo "copie incomplète (fin de pg_dump absente) : $F" >&2; exit 1; }
read -r -p "Remplacer la base actuelle par $F ? (oui/non) " ok
[ "$ok" = "oui" ] || exit 1
# Même verrou que deploy/update.sh : jamais de restauration pendant une mise à jour, ni l'inverse.
mkdir -p backups
# L’agent garde le verrou depuis la validation de l’archive. Ne le reprendre
# sur son descripteur hérité que s'il désigne bien ce fichier. Toujours flock.
if [ "${2:-}" != --vigie ] || ! [ /proc/self/fd/9 -ef backups/.maj.verrou ]; then
  exec 9<> backups/.maj.verrou
fi
flock -w 5 9 || { echo "Restauration refusée : une mise à jour ou une autre opération est en cours. Rien n'a été changé." >&2; exit 75; }

# Une reprise en attente a la priorité sur toute nouvelle restauration.
[ ! -e data/backup/.vigie/reprise.json ] \
  || { echo "Restauration refusée : une restauration précédente est en cours de reprise. Rien n'a été changé. Réessayez dans 5 minutes." >&2; exit 75; }
psqlb() { docker compose exec -T db psql -X -U hub -q -v ON_ERROR_STOP=1 "$@"; }
PROV=hub_restauration
ANCIENNE=hub_remplacee
# Restes d'une restauration interrompue : jamais la base en service.
psqlb -d postgres -c "DROP DATABASE IF EXISTS $PROV WITH (FORCE);" -c "DROP DATABASE IF EXISTS $ANCIENNE WITH (FORCE);"
abandon() {
  psqlb -d postgres -c "DROP DATABASE IF EXISTS $PROV WITH (FORCE);" >/dev/null 2>&1 || true
  echo "$1 : restauration abandonnée, la base en service n'a pas été touchée" >&2
  exit 1
}

# 1. Rechargement complet à côté. La moindre erreur SQL (ou de lecture du fichier) arrête tout.
psqlb -d postgres -c "CREATE DATABASE $PROV OWNER hub;" || abandon "base provisoire impossible à créer"
gunzip -c "$F" | psqlb -d "$PROV" || abandon "la sauvegarde ne se recharge pas en entier ($F)"
# Base restaurée = nouvelle instance du hub pour les stations (docs/contrat-api/04) : leurs curseurs
# et générations ne valent plus, elles se réconcilient au lieu de voir des compteurs reculer.
psqlb -d "$PROV" -c \
  "DO \$\$ BEGIN IF to_regclass('hub_instance') IS NOT NULL THEN UPDATE hub_instance SET instance_id = gen_random_uuid(), created_at = now(); END IF; END \$\$;" \
  || abandon "identifiant d'instance impossible à renouveler"

# Tant que le hub tourne, valider toutes les empreintes de la copie puis appliquer
# localement les migrations suivantes sur la seule base provisoire.
if [ "${2:-}" = --vigie ]; then
  read -r version < "${F%/*}/migration" || abandon "version de la copie absente"
  docker compose exec -T backoffice /usr/local/bin/hubctl migrate-restore finish "$version" \
    || abandon "historique incompatible ou migration impossible"
  migrations() {
    psqlb -d "$1" -At -c "SELECT version, success, encode(checksum,'hex') FROM _sqlx_migrations ORDER BY version"
  }
  ici=$(migrations hub) && la=$(migrations "$PROV") && [ -n "$ici" ] && [ "$ici" = "$la" ] \
    || abandon "migrations incompatibles"
fi

# 2. Copie de la base en service pour permettre un retour après l'échange. Nom provisoire puis
# vérification : tronquée, elle ne doit ni passer pour valide ni laisser la restauration continuer.
mkdir -p backups
AVANT="backups/hub-avant-restauration-$(date +%Y%m%d-%H%M%S).sql.gz"
trap 'rm -f "$AVANT.tmp"' EXIT
# (Enchaînement par && : dans une liste « || », set -e ne s'applique pas à l'intérieur.)
(
  umask 077
  docker compose exec -T db pg_dump -U hub -d hub --no-owner | gzip -9 > "$AVANT.tmp" \
    && gunzip -c "$AVANT.tmp" | tail -n 5 | grep -q 'PostgreSQL database dump complete' \
    && mv "$AVANT.tmp" "$AVANT"
) || abandon "copie de la base actuelle incomplète"
echo "base actuelle copiée dans $AVANT"

# 3. Échange. Tous les services qui ouvrent la base (DATABASE_URL) sont arrêtés, et relancés même
# en cas d'échec. Les deux renommages sont dans une transaction : ou les deux, ou aucun.
motif='backoffice|qc|transform|ppp|ssr|vbsd|host'
# Le démarrage relit également les ports et les identifiants de service restaurés.
if [ "${2:-}" = --vigie ]; then motif="$motif|caster|ginan"; fi
# Le moteur du VBS est hors de COMPOSE_PROFILES (tiers/vbsd/installer.sh) : ajouté si son conteneur est là, pour
# qu'il reprenne lui aussi le mot de passe de service et les réglages restaurés.
PROFIL=
[ -z "$(docker compose --profile vbs-moteur ps -aq vbsd 2>/dev/null)" ] || PROFIL='--profile vbs-moteur'
# shellcheck disable=SC2086
SVC=$(docker compose $PROFIL config --services | grep -xE "$motif" | tr '\n' ' ')
if [ "${2:-}" = --vigie ]; then
  # Le minuteur reprend ce journal même après une coupure de la machine.
  # shellcheck disable=SC2086
  python3 -I deploy/host/sauvegarde-vigie.py commencer "$AVANT" $SVC
else
  # Une installation réduite ne crée pas tous les conteneurs déclarés dans Compose.
  # « compose start » refuse un service sans conteneur : ne nommer que ceux qui en ont un.
  # Garder leurs identifiants avant l'arrêt pour repérer aussi un conteneur disparu.
  # shellcheck disable=SC2086
  SVC=$(docker compose $PROFIL ps -a --format '{{.Service}}' $SVC | sort -u | tr '\n' ' ') || abandon "liste des conteneurs indisponible"
  [ -n "$SVC" ] || abandon "aucun conteneur à relancer"
  # shellcheck disable=SC2086
  ids=$(docker compose $PROFIL ps -aq $SVC) || abandon "liste des conteneurs indisponible"
  [ -n "$ids" ] || abandon "aucun conteneur à relancer"
  # Secours si l'arrêt ou l'échange échoue. Après l'échange la relance est contrôlée ci-dessous.
  # shellcheck disable=SC2086
  trap 'docker compose $PROFIL start $SVC || echo "Échec de la relance de secours. Vérifiez docker compose ps -a." >&2' EXIT
fi
# shellcheck disable=SC2086
docker compose $PROFIL stop $SVC
if [ "${2:-}" = --vigie ]; then
  python3 -I deploy/host/sauvegarde-vigie.py poser
fi

psqlb -d postgres \
  -c "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE datname IN ('hub', '$PROV') AND pid <> pg_backend_pid();" \
  -c "BEGIN; ALTER DATABASE hub RENAME TO $ANCIENNE; ALTER DATABASE $PROV RENAME TO hub; COMMIT;" >/dev/null \
  || abandon "échange des bases refusé (une connexion tient encore la base)"
# L'agent vérifie le démarrage avant de libérer l'ancienne base.
if [ "${2:-}" = --vigie ]; then
  touch "$AVANT" || true
  exit 0
fi

# Une copie ordinaire faite entre l'étape 2 et l'échange contient l'ancienne base : la base écartée
# est redatée après elle, et la sauvegarde chiffrée (rtkc-hub-backup.sh) ne la reprend pas.
touch "$AVANT" || true
relancer() {
  local etats
  # shellcheck disable=SC2086
  docker compose $PROFIL start $SVC || return 1
  # Même attente que suivi-maj.sh. Le back-office doit répondre à sa sonde.
  # Pour les services sans sonde, vérifier au moins que le processus tourne.
  for _ in {1..36}; do
    # shellcheck disable=SC2086
    etats=$(docker inspect --format '{{index .Config.Labels "com.docker.compose.service"}} {{.State.Status}}{{if .State.Health}} {{.State.Health.Status}}{{end}}' $ids) || return 1
    if grep -qx 'backoffice running healthy' <<<"$etats" && ! grep -qvE '^[^ ]+ running( healthy)?$' <<<"$etats"; then
      return 0
    fi
    sleep 5
  done
  echo "$etats" >&2
  return 1
}
trap - EXIT
if ! relancer; then
  echo "Base échangée, relance incomplète. Ancienne base conservée ($ANCIENNE), copie dans $AVANT." >&2
  echo "Vérifiez docker compose ps -a et docker compose logs --tail 50." >&2
  exit 1
fi
psqlb -d postgres -c "DROP DATABASE IF EXISTS $ANCIENNE WITH (FORCE);" \
  || echo "attention : l'ancienne base ($ANCIENNE) n'a pas pu être supprimée ; elle le sera à la prochaine restauration" >&2
echo "restauration terminée (services relancés ; base précédente : $AVANT)"
