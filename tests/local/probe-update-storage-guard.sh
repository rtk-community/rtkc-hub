#!/usr/bin/env bash
# Verify the update guard after compose down without starting Docker.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
fixture=$(mktemp -d)
trap 'rmdir "$fixture"' EXIT
cd "$fixture"
eval "$(sed -n '/^verify_storage_overrides() {$/,/^}$/p' "$root/deploy/update.sh")"
docker() {
    case "$*" in
        "compose config --environment") printf '%s\n' "${fixture_env:-}" ;;
        "compose ps -aq") return 0 ;;
        *) return 1 ;;
    esac
}
verify_storage_overrides
touch .postgres-copy-selected
trap 'rm -f .postgres-copy-selected; rmdir "$fixture"' EXIT
if verify_storage_overrides; then
    echo "Update accepted without durable PostgreSQL override" >&2
    exit 1
fi
fixture_env='COMPOSE_FILE=docker-compose.yml:docker-compose.postgres-storage.yml'
verify_storage_overrides
