#!/usr/bin/env python3
"""Connexion par mot de passe via un vrai processus Station isolé, sans récepteur ni Hub.

Usage : python3 scripts/station-totp-local.py /chemin/rtkc-station
Les secrets éphémères et le journal privé restent dans le dossier temporaire.
"""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from http.cookiejar import CookieJar
import secrets


def main():
    binary = str(Path(sys.argv[1]).resolve(strict=True))
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    origin = f"http://127.0.0.1:{port}"

    jar = CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))

    def request(path, body=None):
        data = None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(origin + path, data=data,
                                     headers={"Content-Type": "application/json"})
        try:
            response = opener.open(req, timeout=5)
        except urllib.error.HTTPError as error:
            response = error
        with response:
            return response.status, json.load(response)

    with tempfile.TemporaryDirectory(prefix="station-totp-local-") as tmp:
        root = Path(tmp)
        config = root / "station.toml"
        config.write_text(f'''[station]
name = "test local de connexion"
auto_receivers = false
[api]
listen = "127.0.0.1:{port}"
[[pipeline]]
id = "test"
enabled = false
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:1"
''')
        log = (root / "private-runtime.log").open("wb")
        process = None

        def start():
            p = subprocess.Popen([binary, "--config", str(config)],
                                 env={**os.environ, "STATION_BASE_DIR": str(root)},
                                 stdout=log, stderr=log)
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if p.poll() is not None:
                    raise AssertionError("Station locale arrêtée avant disponibilité")
                try:
                    if request("/api/login")[0] == 200:
                        return p
                except (OSError, urllib.error.URLError):
                    pass
                time.sleep(0.05)
            p.kill()
            p.wait(timeout=5)
            raise AssertionError("délai de démarrage local dépassé")

        try:
            process = start()
            password = {"password": secrets.token_urlsafe(24)}
            assert request("/api/login")[1]["configured"] is False
            assert request("/api/login/setup", password)[0] == 200
            assert request("/api/login")[1]["logged_in"] is True
            assert request("/api/login/setup", password)[0] == 409
            jar.clear()
            assert request("/api/login")[1]["logged_in"] is False
            assert request("/api/login", {"password": "mot de passe incorrect"})[0] == 403
            assert request("/api/login", password)[0] == 200
            assert request("/api/login")[1]["logged_in"] is True
            assert request("/api/logout", {})[0] == 200
            assert request("/api/login")[1]["logged_in"] is False
            print("PASS : création, connexion et révocation de la session Station")
        finally:
            if process is not None and process.poll() is None:
                process.kill()
                process.wait(timeout=5)
            log.close()


if __name__ == "__main__":
    main()
