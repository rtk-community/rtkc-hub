#!/usr/bin/env python3
"""Real Station process, disposable config, loopback Hub. No receiver or service.

Usage: python3 scripts/station-correction-recovery-local.py /path/to/rtkc-station
The Hub commits a declaration then drops the reply. Kill Station, restart it,
confirm again: only GET operation lookup is allowed, then one local correction.
"""
import hashlib
import http.server
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time
import tomllib
import urllib.error
import urllib.parse
import urllib.request
from http.cookiejar import CookieJar
import secrets
from datetime import datetime, timezone


def utc():
    return datetime.now(timezone.utc).isoformat().replace("+00:00", "Z")


class Hub(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    operation = None
    posts = 0
    lookups = 0

    def log_message(self, *_):
        pass

    def reply(self, value, status=200):
        body = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def envelope(self):
        return dict(mountpoint="TEST", hub_instance_id="fixture-instance", time_scale="UTC",
                    observed_at_utc=utc(), stale_after_s=30)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        value = self.envelope()
        if parsed.path == "/api/v1/station/position-check":
            value.update(suggested_delta_enu_m=[0.1, 0, 0],
                         reference=dict(reference_generation=3, source_generation=4))
        elif parsed.path.startswith("/api/v1/station/operations/"):
            type(self).lookups += 1
            q = urllib.parse.parse_qs(parsed.query)
            op = type(self).operation
            if not op or parsed.path.rsplit("/", 1)[1] != op["key"]:
                self.reply(dict(code="operation_unknown"), 404)
                return
            assert q["body_sha256"] == [op["body_sha256"]]
            assert q["kind"] == ["reference_change"]
            value.update(op)
            value["lookup_id"] = q["lookup_id"][0]
        elif parsed.path == "/api/v1/station/meta":
            value.update(api_version="v1", supported=["v1"], capabilities=[])
        else:
            self.reply(dict(code="fixture_unused", retryable=False), 404)
            return
        self.reply(value)

    def do_POST(self):
        if self.path != "/api/v1/station/reference-change":
            self.reply(dict(code="fixture_unexpected_write"), 403)
            return
        body = self.rfile.read(int(self.headers["Content-Length"]))
        assert self.headers["If-Match"] == '"4"'
        assert json.loads(body)["expected_reference_generation"] == 3
        type(self).posts += 1
        type(self).operation = dict(
            key=self.headers["Idempotency-Key"], kind="reference_change", state="committed",
            source_generation=4, reference_generation=3,
            body_sha256=hashlib.sha256(body).hexdigest(), committed_at_utc=utc(), status_code=202,
            result=dict(accepted=True, applied=False, kind="reference_change", mountpoint="TEST",
                        declaration_id=1, reference_generation=3))
        # No HTTP response: the logical effect exists but its ACK is lost.
        self.close_connection = True
        self.connection.shutdown(socket.SHUT_RDWR)
        self.connection.close()


def request(opener, url, body=None):
    req = urllib.request.Request(url, data=None if body is None else json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json"})
    try:
        with opener.open(req, timeout=25) as response:
            return response.status, json.load(response)
    except urllib.error.HTTPError as e:
        return e.code, json.load(e)


def main():
    binary = str(Path(sys.argv[1]).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="station-recovery-local-") as tmp:
        root = Path(tmp)
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Hub)
        server.daemon_threads = True
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        config = root / "station.toml"
        config.write_text(f'''[station]
name = "local fixture"
auto_receivers = false
[api]
listen = "127.0.0.1:{port}"
[[pipeline]]
id = "base"
enabled = false
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:1"
[pipeline.station]
ecef = [6378137.0, 0.0, 0.0]
[[hub]]
url = "http://127.0.0.1:{server.server_port}"
token_file = "test-token"
pipeline = "base"
telemetry = false
events = false
reports = false
metadata = false
update = false
receiver_updates = false
''')
        (root / "test-token").write_text("st1.local.synthetic")
        original = config.read_bytes()
        log = (root / "private-runtime.log").open("wb")
        proc = None
        origin = f"http://127.0.0.1:{port}"
        password = {"password": secrets.token_urlsafe(24)}
        opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(CookieJar()))

        def start():
            p = subprocess.Popen([binary, "--config", str(config)],
                                 env={**os.environ, "STATION_BASE_DIR": str(root)},
                                 stdout=log, stderr=log)
            end = time.monotonic() + 10
            while time.monotonic() < end:
                if p.poll() is not None:
                    raise AssertionError("local Station exited before readiness")
                try:
                    if request(opener, origin + "/api/login")[0] == 200:
                        return p
                except (OSError, urllib.error.URLError):
                    pass
                time.sleep(0.05)
            p.kill()
            p.wait()
            raise AssertionError("local Station readiness timeout")

        try:
            proc = start()
            assert request(opener, origin + "/api/login/setup", password)[0] == 200
            action = dict(pipeline="base", delta_enu_m=[0.1, 0, 0])
            status, response = request(opener, origin + "/api/correction/apply", action)
            assert status == 502 and response["code"] == "correction_pending", (status, response["code"])
            assert config.read_bytes() == original
            assert Hub.posts == 1
            proc.kill()  # SIGKILL: explicit test-only process, no production service.
            proc.wait(timeout=5)
            proc = start()
            assert request(opener, origin + "/api/login", password)[0] == 200
            status, response = request(opener, origin + "/api/correction/apply", action)
            assert status == 202 and response["applied"] is True, (status, response.get("code"))
            assert proc.wait(timeout=5) == 76
            assert Hub.posts == 1 and Hub.lookups == 1, (Hub.posts, Hub.lookups)
            position = tomllib.loads(config.read_text())["pipeline"][0]["station"]["ecef"]
            assert abs(position[0] - 6378137.0) < 1e-8
            assert abs(position[1] - 0.1) < 1e-8 and abs(position[2]) < 1e-8
            records = list((root / "correction-intents").glob("*.json"))
            assert len(records) == 1
            saved = json.loads(records[0].read_text())["record"]
            assert saved["phase"] == "Applied"
            assert saved["intent"]["key"] == Hub.operation["key"]
            applied_config = config.read_bytes()
            proc = start()
            assert request(opener, origin + "/api/login", password)[0] == 200
            status, response = request(opener, origin + "/api/correction/apply", action)
            assert status == 502 and response["code"] == "correction_pending"
            assert Hub.posts == 1 and Hub.lookups == 1
            assert config.read_bytes() == applied_config
            print("PASS: real Station + loopback Hub; lost ACK, SIGKILL, explicit confirmation")
            print("PASS: one POST, one read-only lookup, one local 0.1 m synthetic correction, exit 76")
            print("PASS: after restart, unchanged Hub reference cannot apply the same offset twice")
            print("LIMIT: simulated Hub, no PostgreSQL crash, power cut, receiver or production service")
        finally:
            if proc is not None and proc.poll() is None:
                proc.kill()
                proc.wait(timeout=5)
            log.close()
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    main()
