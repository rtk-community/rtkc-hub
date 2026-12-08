"""Exercise 0005 on a loopback-only caster with a synthetic NTRIP source."""
import base64
from contextlib import ExitStack
import http.client
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


def basic(user, secret):
    return "Basic " + base64.b64encode(f"{user}:{secret}".encode()).decode()


def main(binary):
    with tempfile.TemporaryDirectory() as temp, ExitStack() as stack:
        root = Path(temp)
        (root / "host.auth").write_text("")
        (root / "source.auth").write_text("TEST:TEST:fixture-source\nadmin:admin:fixture-admin\n")
        (root / "blocklist").write_text("127.0.0.1 -1\n")
        (root / "sourcetable").write_text(
            "STR;TEST;TEST;RTCM 3;1077;0;GPS;LOCAL;FRA;0;0;0;0;TEST;none;N;N;0;\nENDSOURCETABLE\n"
        )
        config = root / "caster.yaml"
        config.write_text(f"""listen:
  - port: 22105
    ip: 127.0.0.1
host_auth_file: {root}/host.auth
source_auth_file: {root}/source.auth
sourcetable_file: {root}/sourcetable
blocklist_file: {root}/blocklist
access_log: {root}/access.log
log: {root}/caster.log
log_level: INFO
admin_user: admin
""")
        caster = subprocess.Popen([str(Path(binary).resolve(strict=True)), "-c", str(config)], cwd=root)

        def cleanup():
            caster.terminate()
            caster.wait(timeout=5)

        stack.callback(cleanup)
        for _ in range(50):
            try:
                source = stack.enter_context(socket.create_connection(("127.0.0.1", 22105), timeout=1))
                break
            except ConnectionRefusedError:
                time.sleep(.1)
        else:
            raise AssertionError("caster did not start")
        source.sendall(b"SOURCE fixture-source /TEST\r\nSource-Agent: NTRIP fixture\r\n\r\n")
        assert b"200" in source.recv(1024)
        fixtures = [("rv-fixture", "rv-fixture"), ("ws-fixture", "ws-fixture"),
                    ("ordinary-user", None), (None, None)]
        for i, (user, _) in enumerate(fixtures):
            client = stack.enter_context(socket.create_connection(("127.0.0.1", 22105), timeout=1))
            auth = f"Authorization: {basic(user, 'fixture-rover-secret')}\r\n" if user else ""
            client.sendall(f"GET /TEST HTTP/1.1\r\nHost: localhost\r\n"
                           f"User-Agent: NTRIP fixture-{i}\r\n{auth}\r\n".encode())
            assert b"200" in client.recv(1024)
        conn = http.client.HTTPConnection("127.0.0.1", 22105, timeout=2)
        stack.callback(conn.close)
        conn.request("GET", "/adm/api/v1/net?user=admin&password=fixture-admin")
        response = conn.getresponse()
        assert response.status == 200, response.status
        body = response.read()
        rows = json.loads(body)
        by_agent = {v.get("user_agent"): v for v in rows.values() if v.get("type") == "client"}
        for i, (_, expected) in enumerate(fixtures):
            row = by_agent[f"NTRIP fixture-{i}"]
            assert row.get("user") == expected, row
        assert all(secret not in body for secret in
                   (b"fixture-source", b"fixture-admin", b"fixture-rover-secret", b"ordinary-user"))
        print("0005: rv/ws included, ordinary and absent identities omitted, secrets absent")


if __name__ == "__main__":
    main(sys.argv[1])
