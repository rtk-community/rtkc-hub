"""Real disposable PostgreSQL: no host mounts, no network, no existing DB touched."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import tarfile
import io
import sys
import uuid
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "deploy/failover"))
from postgres_control import PostgresControl, PostgresService
from maintenance_jobs import digest
from state import StateStore
from storage_copy import open_directory, prepare_copy, scan

DOCKER = ["docker", "-H", "unix:///var/run/docker.sock"]
scope = uuid.uuid4().hex
container = None
checks = []

def docker(args, timeout=45):
    return subprocess.run(DOCKER + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout, check=False)

def checked(args):
    result = docker(args)
    if result.returncode:
        raise RuntimeError("local Docker fixture command failed")
    return result.stdout.decode().strip()

POSTGRES = subprocess.run([sys.executable, "-I", str(Path(__file__).resolve().parents[2] / "tools/images_epinglees.py"), "image", "postgres"],
                          stdout=subprocess.PIPE, check=True).stdout.decode().strip()
image = json.loads(checked(["image", "inspect", POSTGRES]))[0]["Id"]

def owned():
    value = json.loads(checked(["inspect", container]))[0]
    if (value["Id"] != container or value["Image"] != image
            or value["Config"]["Labels"].get("io.rtkc.pg-test") != scope
            or value["HostConfig"]["NetworkMode"] != "none"):
        raise RuntimeError("fixture ownership changed")

def run(args):
    owned()
    result = docker(["exec", "-e", "LC_ALL=C", container, *args])
    return result.returncode, result.stdout.decode()

def check(name, value):
    if not value:
        raise AssertionError(name)
    checks.append(name)

try:
    container = checked(["run", "-d", "--pull=never", "--network=none", "--read-only",
        "--tmpfs", "/tmp:rw,nosuid,nodev,size=512m",
        "--tmpfs", "/run/rtkc-pg-selection:rw,mode=1777",
        "--tmpfs", "/var/lib/rtkc-pg-copies:rw,mode=1777,size=512m", "--user", "postgres",
        "--label", "io.rtkc.pg-test=" + scope, "--entrypoint", "sleep", image, "600"])
    owned()
    binary = "/usr/lib/postgresql/19/bin"
    check("initdb", run([binary + "/initdb", "-D", "/tmp/data", "--no-locale", "--auth=trust"])[0] == 0)
    def start(data="/tmp/data"):
        return run([binary + "/pg_ctl", "-D", data, "-l", "/tmp/pg.log", "-w", "-t", "30",
                    "-o", "-h '' -k /tmp -p 55432", "start"])[0] == 0
    check("start_isolated_cluster", start())
    control = PostgresControl(run, "/tmp/data", binary)
    identity = control.identity()["system_identifier"]
    check("running_before_stop", control.running())
    def sql(statement):
        code, output = run([binary + "/psql", "-XAt", "-v", "ON_ERROR_STOP=1",
                            "-h", "/tmp", "-p", "55432", "-d", "postgres", "-c", statement])
        if code != 0:
            raise RuntimeError("fixture SQL failed")
        return output.strip()

    sql("CREATE TABLE migration_probe AS SELECT i FROM generate_series(1, 100) i")
    expected = sql("SELECT count(*), sum(i) FROM migration_probe")
    check("clean_fast_stop", control.stop(identity)["clean_shutdown"])
    check("process_stopped", not control.running())
    with tempfile.TemporaryDirectory(prefix="pg-copy-probe-") as temporary:
        root = Path(temporary)
        source = root / "source"
        target = root / "target"
        journal = root / "journal"
        config = root / "config"
        for directory in (target, journal, config):
            directory.mkdir(mode=0o700)
        owned()
        exported = docker(["exec", container, "tar", "-C", "/tmp/data", "-cf", "-", "."])
        check("export_stopped_cluster", exported.returncode == 0)
        source.mkdir(mode=0o700)
        with tarfile.open(fileobj=io.BytesIO(exported.stdout)) as archive:
            archive.extractall(source, filter="data")
        fd = open_directory(str(source))
        try:
            manifest = digest(scan(fd))
        finally:
            os.close(fd)
        with StateStore(str(journal)) as store:
            store.save({"schema": 1, "phase": "idle"})
            copied = prepare_copy(store, str(source), str(target), expected_manifest=manifest)
        candidate = target / copied["candidate"]
        owned()
        migrated = "/var/lib/rtkc-pg-copies/" + candidate.name
        checked(["exec", container, "mkdir", "-m", "700", migrated])
        payload = io.BytesIO()
        with tarfile.open(fileobj=payload, mode="w") as archive:
            archive.add(candidate, arcname=".")
        imported = subprocess.run(
            DOCKER + ["exec", "-i", container, "tar", "-C", migrated, "-xf", "-"],
            input=payload.getvalue(), capture_output=True, timeout=45,
        )
        check("import_verified_copy", imported.returncode == 0)
        clone = PostgresControl(run, migrated, binary)
        check("copy_identity_and_clean_shutdown", clone.clean(identity)["clean_shutdown"])
        def compose_start(data):
            entrypoint = Path(__file__).resolve().parents[2] / "deploy/failover/postgres-compose-entrypoint.sh"
            files = [
                ("/tmp/entrypoint.sh", entrypoint.read_bytes()),
                ("/run/rtkc-pg-selection/state.json",
                 json.dumps({"data_directory": data}, separators=(",", ":")).encode() + b"\n"),
            ]
            for name, content in files:
                result = subprocess.run(
                    DOCKER + ["exec", "-i", container, "sh", "-c", 'cat > "$1"', "sh", name],
                    input=content, capture_output=True, timeout=10,
                )
                if result.returncode:
                    return False
            owned()
            checked(["exec", "-d", "-e", "RTKC_PG_COPY_ROOT=/var/lib/rtkc-pg-copies",
                     container, "sh", "/tmp/entrypoint.sh", "postgres", "-h", "",
                     "-k", "/tmp", "-p", "55432"])
            for _ in range(50):
                try:
                    if sql("SELECT 1") == "1":
                        return True
                except RuntimeError:
                    time.sleep(0.1)
            return False

        def service(store):
            return PostgresService(
                store, lambda data: PostgresControl(run, data, binary),
                compose_start, lambda: sql("SHOW data_directory"), identity,
            )

        with StateStore(str(config)) as store:
            store.save({"data_directory": "/tmp/data"})
            service(store).switch("/tmp/data", migrated)
        with StateStore(str(config)) as store:
            service(store).resume(migrated)
        check("restart_on_verified_copy", clone.running())
        check("sql_uses_copy", sql("SHOW data_directory") == migrated)
        check("committed_rows_preserved", sql("SELECT count(*), sum(i) FROM migration_probe") == expected)
        check("original_retained_and_stopped", control.clean(identity)["clean_shutdown"])
        clone.stop(identity)
    check("restart_fixture", start())
    check("immediate_stop_fixture", run([binary + "/pg_ctl", "-D", "/tmp/data", "-m", "immediate", "-w", "stop"])[0] == 0)
    try:
        control.clean(identity)
    except ValueError:
        rejected = True
    else:
        rejected = False
    check("unclean_process_absence_rejected", rejected)
finally:
    if container is not None:
        owned()
        checked(["rm", "-f", container])
report = {"result": "PASS", "checks": checks, "image": image,
          "scope": "Real isolated PostgreSQL, verified offline copy, fixture config switch and SQL after restart; no production or physical SSD qualification",
          "cleanup": "exact owned disposable container removed"}
Path(os.environ["PG_SHUTDOWN_REPORT"]).write_text(json.dumps(report, indent=2) + "\n")
print(json.dumps({"result": "PASS", "checks": len(checks)}))
