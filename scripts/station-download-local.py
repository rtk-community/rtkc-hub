#!/usr/bin/env python3
"""Téléchargements HTTP d'une Station temporaire : octets, clients lents et annulation.

Aucun Hub, récepteur ou service système. Usage : script /chemin/rtkc-station
"""
import hashlib
import gzip
import http.client
import json
from http.cookies import SimpleCookie
import secrets
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


def main():
    binary = str(Path(sys.argv[1]).resolve(strict=True))
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    with tempfile.TemporaryDirectory(prefix="station-download-local-") as tmp:
        root = Path(tmp)
        config = root / "station.toml"
        config.write_text(f'''[station]
name = "test local téléchargement"
auto_receivers = false
[api]
listen = "127.0.0.1:{port}"
[[pipeline]]
id = "test"
enabled = false
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:1"
[[pipeline.output]]
kind = "file"
dir = "archive"
''')
        directory = root / "archive/20261107"
        directory.mkdir(parents=True)
        small = directory / "small.rtcm"
        data = bytes(range(256)) * 8192
        small.write_bytes(data)
        large = directory / "large.rtcm"
        with large.open("wb") as file:
            file.truncate(512 * 1024 * 1024)
        log = (root / "private-runtime.log").open("wb")
        process = subprocess.Popen([binary, "--config", str(config)],
                                   env={**os.environ, "STATION_BASE_DIR": str(root)},
                                   stdout=log, stderr=log)
        clients = []
        responses = []

        session = {}

        def get(path):
            client = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            clients.append(client)
            client.request("GET", path, headers=session)
            response = client.getresponse()
            responses.append(response)
            return client, response

        def url(name):
            return f"/api/records/file?pipeline=test&index=0&path=20261107/{name}"

        def rss():
            for line in Path(f"/proc/{process.pid}/status").read_text().splitlines():
                if line.startswith("VmRSS:"):
                    return int(line.split()[1]) * 1024
            raise AssertionError("RSS local absent")

        try:
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                assert process.poll() is None, "Station locale arrêtée"
                try:
                    client, response = get("/api/login")
                    assert response.status == 200
                    response.read()
                    client.close()
                    break
                except OSError:
                    time.sleep(.05)
            else:
                raise AssertionError("Station locale non disponible")
            with_login = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            try:
                with_login.request("POST", "/api/login/setup",
                                   json.dumps({"password": secrets.token_urlsafe(24)}),
                                   {"Content-Type": "application/json"})
                response = with_login.getresponse()
                assert response.status == 200
                cookie = SimpleCookie(response.getheader("Set-Cookie"))
                assert len(cookie) == 1
                session["Cookie"] = next(iter(cookie.values())).OutputString(attrs=[])
                response.read()
            finally:
                with_login.close()
            client, response = get(url("small.rtcm"))
            assert response.status == 200
            assert int(response.getheader("Content-Length")) == len(data)
            assert hashlib.sha256(response.read()).digest() == hashlib.sha256(data).digest()
            client.close()
            baseline = rss()
            slow = []
            for _ in range(4):
                client, response = get(url("large.rtcm"))
                assert response.status == 200
                assert int(response.getheader("Content-Length")) == 512 * 1024 * 1024
                slow.append((client, response))
            client, response = get(url("large.rtcm"))
            assert response.status == 429
            response.read()
            client.close()
            client, response = get("/api/status")
            assert response.status == 200
            response.read()
            client.close()
            assert rss() - baseline < 64 * 1024 * 1024, "mémoire proportionnelle aux archives"
            for client, response in slow:
                response.close()
                client.close()
            deadline = time.monotonic() + 5
            while True:
                client, response = get(url("small.rtcm"))
                if response.status == 200:
                    assert response.read() == data
                    client.close()
                    break
                assert response.status == 429 and time.monotonic() < deadline
                response.read()
                client.close()
                time.sleep(.05)
            print("PASS : octets et longueur HTTP exacts sur 2 Mio")
            print("PASS : quatre archives de 512 Mio ouvertes, cinquième refusée, état disponible")
            print("PASS : hausse RSS inférieure à 64 Mio ; créneaux rendus après abandon client")
            def check(name, content, expected):
                (directory / name).write_bytes(content)
                client, response = get(f"/api/records/check?pipeline=test&index=0&path=20261107/{name}")
                assert response.status == expected, (name, response.status)
                result = json.loads(response.read())
                client.close()
                return result
            invalid = b"not a RINEX file\n"
            plain = check("test_MO.rnx", invalid, 200)
            compressed = check("test_MO.rnx.gz", gzip.compress(invalid), 200)
            assert plain == compressed and not plain["conform"]
            check("test_MO.rnx.gz", gzip.compress(invalid)[:-1], 422)
            check("test_MO.rnx", "é".encode(), 422)
            check("test_MO.rnx", b"x\n" * 500_001, 422)
            too_large = directory / "large_MO.rnx"
            with too_large.open("wb") as file:
                file.truncate(16 * 1024 * 1024 + 1)
            client, response = get("/api/records/check?pipeline=test&index=0&path=20261107/large_MO.rnx")
            assert response.status == 422
            response.read()
            client.close()
            assert check("test_MO.rnx", invalid, 200) == plain
            client, response = get("/api/records")
            assert response.status == 200
            listing = json.loads(response.read())
            client.close()
            assert listing["partial"] is False
            assert len(listing["recordings"]) == 1
            assert listing["recordings"][0]["unavailable"] is False
            assert len(listing["recordings"][0]["days"][0]["files"]) == 5
            def delete(name, headers):
                client = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                clients.append(client)
                client.request("POST", "/api/records/delete", json.dumps({"pipeline": "test", "index": 0,
                    "path": f"20261107/{name}"}), {"Content-Type": "application/json", **headers})
                response = client.getresponse()
                status = response.status
                result = json.loads(response.read())
                response.close()
                client.close()
                return status, result
            assert delete("small.rtcm", {})[0] == 401
            assert small.read_bytes() == data
            status, deleted = delete("small.rtcm", session)
            assert status == 200 and deleted["bytes"] == len(data)
            assert not small.exists()
            assert delete("small.rtcm", session)[0] == 404
            print("PASS : contrôle HTTP plain/gzip identique ; non-conformité distinguée du refus de lecture")
            print("PASS : gzip tronqué, texte non ASCII, budget lignes/taille refusés ; contrôle suivant disponible")
            print("PASS : liste HTTP complète et disponible, cinq archives recensées")
            print("PASS : suppression HTTP refusée sans autorisation, puis appliquée une fois après confirmation")
            print("LIMITE : fichiers synthétiques PC ; contenu modifié en place et matériel non qualifiés")
        finally:
            for response in responses:
                response.close()
            for client in clients:
                client.close()
            if process.poll() is None:
                process.kill()
                process.wait(timeout=5)
            log.close()


if __name__ == "__main__":
    main()
