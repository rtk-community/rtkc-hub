#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Cluster jetable, sans écoute TCP ni connexion à une instance existante.
set -euo pipefail
export PATH="$(pg_config --bindir):$PATH"
unset PGHOST PGHOSTADDR PGSERVICE PGSERVICEFILE PGOPTIONS PGUSER PGDATABASE PGPORT
python3 -I - <<'PY'
import subprocess
import tempfile

with tempfile.TemporaryDirectory(prefix="station-pg-") as tmp:
    def run(*cmd):
        subprocess.run(cmd, check=True)
    run("initdb", "-D", tmp, "--no-locale", "-E", "UTF8", "--no-sync", "-A", "trust")
    run("pg_ctl", "-D", tmp, "-o", f"-h '' -k '{tmp}' -c max_connections=8 -c shared_buffers=12MB",
        "-l", tmp + "/log", "-w", "start")
    try:
        run("psql", "-X", "-v", "ON_ERROR_STOP=1", "-h", tmp, "-d", "postgres",
            "-f", "tests/station_position.sql")
    finally:
        run("pg_ctl", "-D", tmp, "-m", "fast", "-w", "stop")
PY
