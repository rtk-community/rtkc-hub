"""Recreate only a disposable Compose database and verify the copied rows."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "deploy/failover"))
from maintenance_jobs import digest
from postgres_compose import ComposePostgres
from postgres_control import PostgresControl
from state import StateStore
from storage_copy import open_directory, prepare_copy, scan

project = "rtkc-pg-test-" + uuid.uuid4().hex
POSTGRES = subprocess.run([sys.executable, "-I", str(ROOT / "tools/images_epinglees.py"), "image", "postgres"],
                          stdout=subprocess.PIPE, check=True).stdout.decode().strip()
docker = ["docker", "-H", "unix:///var/run/docker.sock"]

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    source, copies, config, journal = [
        root / name for name in ("source", "copies", "config", "journal")
    ]
    for directory in (source, copies, config, journal):
        directory.mkdir(mode=0o700)
    base = root / "compose.json"
    override = root / "override.yml"
    base.write_text(json.dumps({"services": {"db": {
        "image": POSTGRES, "network_mode": "none", "command": ["postgres"],
        "user": f"{os.getuid()}:{os.getgid()}",
        "environment": {"POSTGRES_HOST_AUTH_METHOD": "trust",
                        "PGDATA": "/var/lib/postgresql/data"},
        "volumes": [f"{source}:/var/lib/postgresql/data"],
        "healthcheck": {"test": ["CMD", "pg_isready", "-U", "postgres"],
                        "interval": "1s", "timeout": "2s", "retries": 20},
    }}}))
    override.write_text((ROOT / "docker-compose.postgres-storage.yml").read_text().replace(
        "./deploy/failover/postgres-compose-entrypoint.sh",
        str(ROOT / "deploy/failover/postgres-compose-entrypoint.sh")))
    env = {**os.environ, "RTKC_PG_COPY_ROOT": str(copies),
           "RTKC_PG_SELECTION_DIR": str(config)}
    compose = docker + ["compose", "-p", project, "-f", str(base)]
    binary = "/usr/lib/postgresql/19/bin"

    def run(args):
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=75)
        if result.returncode:
            raise RuntimeError(result.stderr[-1500:])
        return result.stdout.strip()

    def sql(query):
        return run(compose + ["exec", "-T", "db", "psql", "-U", "postgres",
                              "-XAt", "-v", "ON_ERROR_STOP=1", "-c", query])

    def control_for(path):
        def probe(args):
            if args[0].endswith("/pg_ctl") and args[-1] == "status":
                # Offline inspection is valid only while this directory has no postmaster PID.
                return (0 if (Path(path) / "postmaster.pid").exists() else 3), ""
            result = subprocess.run(docker + [
                "run", "--rm", "--pull=never", "--network=none",
                "--user", f"{os.getuid()}:{os.getgid()}", "-v", path + ":/cluster:ro",
                "--entrypoint", args[0], POSTGRES, "/cluster",
            ], capture_output=True, text=True, timeout=20)
            return result.returncode, result.stdout
        return PostgresControl(probe, path, binary)

    try:
        run(compose + ["up", "-d", "--pull", "never", "--wait", "--wait-timeout", "60", "db"])
        original = run(compose + ["ps", "--all", "--quiet", "db"])
        sql("CREATE TABLE probe AS SELECT i FROM generate_series(1,100) i")
        expected = sql("SELECT count(*), sum(i) FROM probe")
        run(compose + ["stop", "db"])
        control = control_for(str(source))
        identity = control.identity()["system_identifier"]
        control.clean(identity)
        fd = open_directory(str(source))
        try:
            manifest = digest(scan(fd))
        finally:
            os.close(fd)
        with StateStore(str(journal)) as store:
            store.save({"schema": 1, "phase": "idle"})
            copied = prepare_copy(store, str(source), str(copies), expected_manifest=manifest)
        candidate = str(copies / copied["candidate"])
        adapter = ComposePostgres(run, project, str(base), str(override), original)
        with StateStore(str(config)) as store:
            store.save({"data_directory": str(source)})
            # SQL reports the in-container path. Translate only the exact registered copy.
            def active():
                observed = sql("SHOW data_directory")
                if observed != "/var/lib/rtkc-pg-copies/" + Path(candidate).name:
                    raise ValueError("unexpected PostgreSQL path")
                return candidate
            service = adapter.service(store, control_for, active, identity)
            service.switch(str(source), candidate)
            service.resume(candidate)
        assert run(compose + ["ps", "--quiet", "db"]) != original
        assert sql("SELECT count(*), sum(i) FROM probe") == expected
        control.clean(identity)
        print("PASS: Compose recreated db, selected the copy and preserved 100 rows")
    finally:
        run(compose + ["down", "--timeout", "10"])
