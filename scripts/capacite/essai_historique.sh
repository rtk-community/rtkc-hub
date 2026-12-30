#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Deux bases sur une grappe neuve en boucle locale.
set -euo pipefail
ICI=$(cd "$(dirname "$0")" && pwd)
cd "$ICI/../../c/rtkc-hub"
bash tools/base_jetable.sh bash -eu -s <<'FIN'
psql -X -v ON_ERROR_STOP=1 "$MH_PUB_DB_URL" -c 'CREATE DATABASE banc_grand_reseau'
export BASE="${MH_PUB_DB_URL%/*}/banc_grand_reseau"
python3 -IB -c 'import sys, os; sys.path.insert(0,"tools"); import rust_fige; rust_fige.migrer_c(os.environ["BASE"])'
essayer() {
    psql -X -v ON_ERROR_STOP=1 "$BASE" \
        -c "CREATE TEMP TABLE grand_reseau(mp text PRIMARY KEY); INSERT INTO grand_reseau VALUES ('C00001'),('C00002');" \
        -f ../../scripts/capacite/historique_grand_reseau.sql
}
essayer
if essayer; then echo 'historique dupliqué' >&2; exit 1; fi
test "$(psql -XAt "$BASE" -c 'SELECT count(*) FROM stream_qc')" = 17280
FIN
