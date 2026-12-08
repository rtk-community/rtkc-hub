"""Station owner API through the real socket, with a synthetic storage adapter."""
import json
import os
from pathlib import Path
import subprocess
import sys
from threading import Event, Thread
import time
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "deploy/failover"))
from maintenance_jobs import StorageJob
from maintenance_service import MaintenanceService
from test_maintenance_jobs import Jobs

docker = ["docker", "-H", "unix:///var/run/docker.sock"]
fixture = Jobs()
fixture.setUp()
container = None
try:
    adapter, source, _ = fixture.storage()
    adapter.registry = lambda: {
        "datasets": [{"id": "archives"}],
        "targets": [{"id": "ssd-one", "kind": "ssd", "free_bytes": 10**10}],
    }
    root = fixture.root
    config = root / "station"
    config.mkdir(mode=0o700)
    (config / "station.toml").write_text(
        '[api]\nlisten="127.0.0.1:8080"\n[[pipeline]]\nid="test"\n'
        '[[pipeline.input]]\nkind="tcp"\naddress="127.0.0.1:1"\n'
    )
    secrets = config / "secrets"
    secrets.mkdir(mode=0o700)
    code = secrets / "action-code"
    code.write_text("ABCDE-FGHJK")
    code.chmod(0o600)
    sock = root / "socket"
    sock.mkdir(mode=0o700)
    job = StorageJob(fixture.store, fixture.copy, adapter)
    with MaintenanceService(None, str(sock), job, fixture.journal("plans")) as service:
        stop = Event()
        worker = Thread(target=service.run, args=(stop,), daemon=True)
        worker.start()
        try:
            container = subprocess.check_output(docker + [
                "run", "-d", "--pull=never", "--network=none", "--name",
                "rtkc-station-storage-" + uuid.uuid4().hex,
                "--user", f"{os.getuid()}:{os.getgid()}",
                "-v", f"{config}:/fixture", "-v", f"{sock}:/socket:ro",
                "-e", "HOST_MAINTENANCE_SOCKET=/socket/control.sock",
                "--entrypoint", "/usr/local/bin/rtkc-station",
                os.environ.get("RTKC_TEST_STATION_IMAGE", "rtkc-lot2-test/station:b33a6f4"),
                "--config", "/fixture/station.toml",
            ], text=True, timeout=20).strip()

            def post(request, owner="ABCDE-FGHJK"):
                payload = json.dumps({"code": owner, "request": request}).encode()
                header = ("POST /api/system/storage HTTP/1.1\r\nHost: localhost\r\n"
                          "Connection: close\r\nContent-Type: application/json\r\n"
                          f"Content-Length: {len(payload)}\r\n\r\n").encode()
                response = subprocess.check_output(docker + [
                    "exec", "-i", container, "bash", "-c",
                    "exec 3<>/dev/tcp/127.0.0.1/8080; cat >&3; cat <&3",
                ], input=header + payload, stderr=subprocess.PIPE, timeout=10)
                headers, body = response.split(b"\r\n\r\n", 1)
                return int(headers.split()[1]), json.loads(body)

            for _ in range(30):
                try:
                    status, result = post({"command": "status"})
                    break
                except subprocess.CalledProcessError:
                    time.sleep(0.2)
            else:
                raise RuntimeError("Station API unavailable")
            assert status == 200 and result["available"], (status, result)
            assert post({"command": "status"}, owner="invalid")[0] != 200
            status, preview = post({"command": "preview", "dataset": "archives", "target": "ssd-one"})
            assert status == 200, preview
            apply = {"command": "apply", "plan_token": preview["plan_token"], "confirmed": True}
            status, result = post(apply)
            assert status == 200 and result["original_retained"], (status, result)
            assert (adapter.path / "sample").read_bytes() == (source / "sample").read_bytes()
            assert post(apply)[0] != 200
            print("PASS: Station owner API preview, confirmed verified copy, source retention, replay refusal")
        finally:
            if container:
                subprocess.run(docker + ["rm", "-f", container], check=True, timeout=15,
                               stdout=subprocess.DEVNULL)
            stop.set()
            worker.join(3)
finally:
    fixture.tearDown()
