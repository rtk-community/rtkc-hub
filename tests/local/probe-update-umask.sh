#!/usr/bin/env bash
# Exercise update.sh with local stand-ins for Git, Docker and host operations.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
fixture=$(mktemp -d)
trap 'rm -rf -- "$fixture"' EXIT
mkdir -p "$fixture/deploy" "$fixture/data/antex"
cp "$root/deploy/update.sh" "$root/deploy/maintenance.sh" "$root/deploy/git-depot.sh" "$fixture/deploy/"
export RTKC_MAINTENANCE_DIR="$fixture/maintenance"
printf 'HOST_AGENT_TOKEN=fixture\nHUB_TLS_SANS=127.0.0.1\n' > "$fixture/.env"
printf 'fixture\n' > "$fixture/data/antex/igs20.atx"

git() {
    case "$1" in
        rev-parse) printf 'fixture\n' ;;
        fetch) : ;;
        merge) printf 'created by update\n' > new-file ;;
        *) return 1 ;;
    esac
}
docker() {
    case "$*" in
        'compose exec -T db pg_dump -U hub -d hub --no-owner')
            printf '%s\n' 'PostgreSQL database dump complete' ;;
        'compose build') test "$(stat -c %a new-file)" = 644 ;;
        'compose config --environment'|'compose ps -aq'|'compose up -d --remove-orphans'|'image prune -f'|'compose ps') : ;;
        *) return 1 ;;
    esac
}
id() { printf '1000\n'; }
chown() { :; }
export -f git docker id chown
unset SUDO_USER
umask 022
bash "$fixture/deploy/update.sh" fixture
test "$(stat -c %a "$fixture/new-file")" = 644
archives=("$fixture"/backups/hub-avant-maj-*.sql.gz)
test "${#archives[@]}" -eq 1
test "$(stat -c %a "${archives[0]}")" = 600
# Maintenance déclarée au banc d'endurance, refermée avec le code de sortie.
test ! -e "$fixture/maintenance/en-cours.json"
grep -q '"motif": "mise à jour du hub (update.sh)", "code": 0}' "$fixture/maintenance/journal.jsonl"
