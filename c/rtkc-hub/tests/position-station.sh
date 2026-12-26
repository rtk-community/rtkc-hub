#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Cluster jetable, sans écoute TCP ni connexion à une instance existante.
set -euo pipefail
export PG_BIN="${PG_BIN:-$(pg_config --bindir)}"
unset PGHOST PGHOSTADDR PGSERVICE PGSERVICEFILE PGOPTIONS PGUSER PGDATABASE PGPORT
python3 -I - <<'PY'
import os
import shutil
from pathlib import Path
import subprocess
import tempfile

with tempfile.TemporaryDirectory(prefix="station-pg-") as tmp:
    # Un dépôt peut être inaccessible au compte postgres. Conserver le chemin
    # relatif de la migration pour que la commande \ir lise le même fichier.
    src = Path("tests/station_position.sql")
    migration = Path("../../../crates/hub/migrations/0195_station_position.sql")
    script = Path(tmp)/"fixtures/c/rtkc-hub/tests"/src.name
    script.parent.mkdir(parents=True)
    target = (script.parent/migration).resolve()
    target.parent.mkdir(parents=True)
    shutil.copyfile(src, script)
    shutil.copyfile(src.parent/migration, target)
    prefix = []
    if os.geteuid() == 0:
        for path in [Path(tmp), *Path(tmp).rglob("*")]:
            shutil.chown(path, user="postgres")
        prefix = ["runuser", "-u", "postgres", "--"]
    def run(program, *args, **kwargs):
        exe = os.path.join(os.environ["PG_BIN"], program)
        subprocess.run([*prefix, exe, *args], check=True, **kwargs)
    data = tmp + "/data"
    run("initdb", "-D", data, "--no-locale", "-E", "UTF8", "--no-sync", "-A", "trust")
    run("pg_ctl", "-D", data, "-o", f"-h '' -k '{tmp}' -c max_connections=8 -c shared_buffers=12MB",
        "-l", tmp + "/log", "-w", "start")
    try:
        run("psql", "-X", "-v", "ON_ERROR_STOP=1", "-h", tmp, "-d", "postgres",
            "-f", str(script))
    finally:
        run("pg_ctl", "-D", data, "-m", "fast", "-w", "stop")
PY
