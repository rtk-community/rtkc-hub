"""Isolated core smoke test. No host ports, devices, Docker socket or GNSS feeds."""
import json
import os
import sys
from threading import Event, Thread
from pathlib import Path
import subprocess
import tempfile
import uuid

repo = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(repo / "deploy/failover"))
from storage_install import controller, provision
from storage_lease import MaintenanceGate

class Adapter:
    def registry(self):
        return {"datasets": [{"id": "fixture"}], "targets": []}
project = "rtkc-core-test-" + uuid.uuid4().hex
docker = ["docker", "-H", "unix:///var/run/docker.sock"]
tag = os.environ.get("RTKC_TEST_IMAGE_PREFIX", "rtkc-lot2-test/")
revision = os.environ.get("RTKC_TEST_IMAGE_TAG", "b33a6f4")
def officielle(name):
    return subprocess.run([sys.executable, "-I", str(repo / "tools/images_epinglees.py"), "image", name],
                          stdout=subprocess.PIPE, check=True).stdout.decode().strip()
def image(name):
    return tag + name + ":" + revision

with tempfile.TemporaryDirectory() as tmp:
    spec = Path(tmp) / "compose.json"
    def mount(name):
        return str(repo / "deploy/caster" / name) + ":/etc/rtkc/" + name + ":ro"
    spec.write_text(json.dumps({
        "networks": {"default": {"internal": True}},
        "volumes": {"generated": {}},
        "services": {
            "db": {"image": officielle("postgres"), "environment": {
                "POSTGRES_DB": "hub", "POSTGRES_USER": "hub", "POSTGRES_PASSWORD": "fixture-db"},
                "healthcheck": {"test": ["CMD", "pg_isready", "-U", "hub", "-d", "hub"],
                                "interval": "2s", "retries": 15}},
            "caster": {"image": image("caster"), "environment": {
                "MAPI_USER": "admin", "MAPI_PASSWORD": "fixture-mapi", "VBS_ENABLE": "0"},
                "volumes": [mount(n) for n in ("caster.yaml", "caster-vbs.yaml",
                    "sourcetable.header", "host.auth", "blocklist")] +
                    ["generated:/etc/rtkc/generated"]},
            "backoffice": {"image": image("hub"), "environment": {
                "DATABASE_URL": "postgres://hub:fixture-db@db:5432/hub",
                "JWT_SECRET": "isolated-fixture-only-000000000000000000",
                "ADMIN_PASSWORD": "fixture-only-password", "CASTER_HOST": "caster",
                "CASTER_PORT": "2101", "CASTER_ADM_PORT": "2103",
                "MAPI_PASSWORD": "fixture-mapi", "HUB_BIND": "0.0.0.0:8080",
                "UPSTREAM_HOST": "caster", "UPSTREAM_PORT": "1", "WG_ENABLE": "0",
                "VBS_ENABLE": "0", "SURVEY_DOWNLOAD": "0", "CASTER_CONFIG_DIR": "/etc/rtkc/generated",
                "SOURCETABLE_HEADER": "/etc/rtkc/sourcetable.header",
                "BLOCKLIST_BASE": "/etc/rtkc/blocklist"},
                "volumes": [mount("sourcetable.header"), mount("blocklist"), "generated:/etc/rtkc/generated"],
                "depends_on": {"db": {"condition": "service_healthy"}},
                "healthcheck": {"test": ["CMD", "bash", "-c", "</dev/tcp/127.0.0.1/8080"],
                                "interval": "2s", "retries": 20}},
            "frontal": {"image": image("frontal"), "environment": {
                "PUBLIC_API_NAME": "api.fixture.invalid", "PUBLIC_NTRIP_NAME": "ntrip.fixture.invalid"},
                "depends_on": ["backoffice", "caster"]},
            "station": {"image": image("station"), "tmpfs": [
                "/etc/rtkc-station:uid=10002,gid=10002,mode=0700",
                "/var/lib/rtkc-station:uid=10002,gid=10002,mode=0700"]},
        },
    }))
    root = Path(tmp) / "storage"
    provision(root, ["fixture"])
    generated = Path(tmp) / "generated"
    generated.mkdir()
    backup = Path(tmp) / "backup.sh"
    backup.write_bytes(subprocess.check_output(["git", "-C", str(repo), "show", "HEAD:deploy/backup.sh"]))
    config = json.loads(spec.read_text())
    services = config["services"]
    user = f"{os.getuid()}:{os.getgid()}"
    for name in ("caster", "backoffice"):
        service = services[name]
        service["user"] = user
        service["volumes"] = [
            f"{generated}:/etc/rtkc/generated" if v.startswith("generated:") else v
            for v in service["volumes"]
        ]
    services["station"]["user"] = user
    services["station"]["tmpfs"] = [
        f"{path}:uid={os.getuid()},gid={os.getgid()},mode=0700"
        for path in ("/etc/rtkc-station", "/var/lib/rtkc-station")
    ]
    for name, command in (("qc", ["gnss-qc"]), ("transform", ["gnss-transform"]),
                          ("ppp", ["gnss-ppp", "live"]), ("ssr", ["gnss-ssr"])):
        services[name] = {"image": image("hub"), "user": user,
                          "command": command, "environment": dict(services["backoffice"]["environment"]),
                          "depends_on": ["backoffice"]}
    services["backoffice"]["environment"]["HOST_AGENT_TOKEN"] = "fixture-host-agent-token"
    services["host"] = {
        "image": image("hub"), "user": user, "command": ["hub-host"],
        "depends_on": ["backoffice"],
        "environment": {
            "HUB_URL": "http://backoffice:8080", "HOST_AGENT_TOKEN": "fixture-host-agent-token",
            "HOST_PROC": "/fixture/proc", "HOST_SYS": "/fixture/sys", "HOST_ROOT": "/fixture/root",
            "HOST_STATE_DIR": "/tmp", "DOCKER_SOCK": "/fixture/absent.sock", "HOST_INTERVAL_S": "1",
        },
    }
    challenge = Path(tmp) / "challenge"
    token_path = challenge / ".well-known/acme-challenge"
    token_path.mkdir(parents=True)
    (token_path / "fixture-token").write_text("fixture-proof")
    services["frontal"]["volumes"] = [f"{challenge}:/var/www/acme:ro"]
    uid_mount = f"uid={os.getuid()},gid={os.getgid()},mode=0700"
    wrapper = ["/bin/bash", "/storage-writer.sh"]
    services["backup"] = {
        "image": officielle("postgres"), "user": user, "depends_on": ["db"],
        "entrypoint": wrapper + ["/bin/sh", "/backup.sh"],
        "volumes": [f"{backup}:/backup.sh:ro"], "tmpfs": ["/backups:" + uid_mount],
        "environment": {"PGPASSWORD": "fixture-db"},
    }
    services["ginan-mongo"] = {
        "image": officielle("mongo"), "user": user,
        "entrypoint": wrapper + ["/usr/local/bin/docker-entrypoint.sh", "mongod"],
        "command": ["--bind_ip", "127.0.0.1", "--quiet", "--wiredTigerCacheSizeGB", "0.25"],
        "tmpfs": ["/data/db:" + uid_mount],
        "healthcheck": {"test": ["CMD", "mongosh", "--quiet", "--eval",
                                 "quit(db.adminCommand({ping:1}).ok === 1 ? 0 : 1)"],
                        "interval": "2s", "retries": 15},
    }
    for name in ("backoffice", "station", "qc", "transform", "ppp", "ssr", "backup", "ginan-mongo", "host"):
        service = services[name]
        service.setdefault("environment", {}).update({
            "RTKC_STORAGE_LOCK_DIR": "/leases", "RTKC_STORAGE_DATASETS": "fixture",
        })
        service.setdefault("volumes", []).append(f"{root / 'leases'}:/leases")
        if name in ("backoffice", "station"):
            service["environment"]["HOST_MAINTENANCE_SOCKET"] = "/storage/control.sock"
            service["volumes"].append(f"{root / 'socket'}:/storage:ro")
        if name in ("backup", "ginan-mongo"):
            service["volumes"].append(f"{repo / 'deploy/failover/storage-writer.sh'}:/storage-writer.sh:ro")
    spec.write_text(json.dumps(config))
    compose = docker + ["compose", "-p", project, "-f", str(spec)]
    def run(*args):
        return subprocess.check_output(compose + list(args), text=True, timeout=100)
    stop = Event()
    socket_service = controller(root, Adapter())
    service = socket_service.__enter__()
    worker = Thread(target=service.run, args=(stop,), daemon=True)
    worker.start()
    try:
        run("up", "-d", "--no-build", "--pull", "never", "--wait", "--wait-timeout", "70")
        network = json.loads(subprocess.check_output(docker + ["network", "inspect", project + "_default"], text=True))[0]
        assert network["Internal"] is True
        for service in services:
            identifier = run("ps", "-q", service).strip()
            record = json.loads(subprocess.check_output(docker + ["inspect", identifier], text=True))[0]
            assert record["State"]["Running"]
            assert not record["HostConfig"]["PortBindings"]
            assert not record["HostConfig"]["Devices"]
        run("exec", "-T", "frontal", "nginx", "-t", "-c", "/var/cache/frontal/nginx.conf")
        challenge_reply = subprocess.check_output(compose + [
            "exec", "-T", "backoffice", "bash", "-c",
            "exec 3<>/dev/tcp/frontal/80; cat >&3; cat <&3",
        ], input=b"GET /.well-known/acme-challenge/fixture-token HTTP/1.1\r\nHost: api.fixture.invalid\r\nConnection: close\r\n\r\n", timeout=10)
        assert challenge_reply.startswith(b"HTTP/1.1 200") and challenge_reply.endswith(b"fixture-proof")
        for _ in range(10):
            observed = run("exec", "-T", "db", "psql", "-U", "hub", "-d", "hub",
                           "-Atc", "SELECT count(*) FROM host_state WHERE updated_at IS NOT NULL").strip()
            if observed == "1":
                break
            Event().wait(1)
        else:
            raise AssertionError("host report missing")
        def post(path, body, token=None):
            payload = json.dumps(body)
            headers = f"POST {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: {len(payload)}\r\n"
            if token:
                headers += f"Authorization: Bearer {token}\r\n"
            response = subprocess.check_output(compose + [
                "exec", "-T", "backoffice", "bash", "-c",
                "exec 3<>/dev/tcp/127.0.0.1/8080; cat >&3; cat <&3",
            ], input=(headers + "\r\n" + payload).encode(), timeout=10)
            head, data = response.split(b"\r\n\r\n", 1)
            assert head.startswith(b"HTTP/1.1 200"), head
            return json.loads(data)
        token = post("/api/v1/auth/login", {"username": "admin", "password": "fixture-only-password"})["token"]
        status = post("/api/v1/host/storage", {"command": "status"}, token)
        assert status["available"] and status["datasets"] == [{"id": "fixture"}]
        with MaintenanceGate(str(root / "leases")) as gate:
            try:
                gate.stopped_dataset("fixture")
            except BlockingIOError:
                pass
            else:
                raise AssertionError("writers did not retain their lease")
        print("PASS: core, workers, backup, MongoDB, host report, ACME HTTP challenge, Hub storage and leases")
    except Exception:
        print(run("logs", "--tail", "15"), flush=True)
        raise
    finally:
        try:
            run("down", "--volumes", "--timeout", "10")
        finally:
            stop.set()
            worker.join(3)
            socket_service.__exit__(None, None, None)
