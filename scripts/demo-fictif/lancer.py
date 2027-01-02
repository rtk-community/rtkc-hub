#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vue locale du profil demo. Aucune publication de port du réseau fictif."""
import json
import secrets
import signal
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ICI = Path(__file__).resolve().parent
PORT = 18038
DOCKER = ["docker", "--host", "unix:///var/run/docker.sock"]
FICHIERS = {
    "/": ("text/html", ICI / "index.html"),
    "/demo.css": ("text/css", ICI / "demo.css"),
    "/demo.js": ("text/javascript", ICI / "demo.js"),
    "/hub.css": ("text/css", ICI.parents[1] / "c/rtkc-hub/vigie/hub.css"),
}


def commande(projet):
    return [*DOCKER, "compose", "--env-file", "/dev/null", "-p", projet,
            "-f", str(ICI / "compose.yml"), "--profile", "demo"]


class Vue(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        if self.headers.get("Host") != f"127.0.0.1:{PORT}":
            self.send_error(403)
            return
        if self.path == "/etat":
            date, releve = self.server.dernier
            contenu = releve if time.monotonic() - date < 6 else b"null"
            mime = "application/json"
        elif self.path in FICHIERS:
            mime, fichier = FICHIERS[self.path]
            contenu = fichier.read_bytes()
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", mime + "; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Security-Policy", "default-src 'self'; img-src data:; frame-ancestors 'none'; base-uri 'none'")
        self.send_header("Content-Length", str(len(contenu)))
        self.end_headers()
        self.wfile.write(contenu)


def recevoir(lignes, vue):
    # Le navigateur n'a aucune route vers Docker ou le Hub. Seuls les relevés
    # réduits du pilote traversent le flux de sortie du client Compose.
    for ligne in lignes:
        if ligne.startswith(b"FICTIF "):
            releve = json.loads(ligne[7:])
            vue.dernier = time.monotonic(), json.dumps(releve).encode()


def main():
    projet = "rtkc-fictif-" + secrets.token_hex(8)
    cmd = commande(projet)
    arret = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: arret.set())
    # Réserver la boucle locale avant toute création de ressource Docker.
    with ThreadingHTTPServer(("127.0.0.1", PORT), Vue) as vue:
        vue.dernier = 0, b"null"
        print(f"Projet fictif {projet}", flush=True)
        client = subprocess.Popen([*cmd, "up", "--no-build", "--pull", "never", "--no-color",
                                   "--no-log-prefix", "--abort-on-container-exit", "--attach", "pilote"],
                                  stdout=subprocess.PIPE, start_new_session=True)
        lecture = threading.Thread(target=recevoir, args=(client.stdout, vue), daemon=True)
        try:
            lecture.start()
            threading.Thread(target=vue.serve_forever, daemon=True).start()
            print(f"Démonstration fictive http://127.0.0.1:{PORT}/ · Ctrl+C pour arrêter", flush=True)
            while not arret.wait(1):
                if client.poll() is not None or not lecture.is_alive():
                    sys.exit("Arrêt imprévu de la démonstration fictive.")
        finally:
            vue.shutdown()
            if client.poll() is None:
                client.terminate()
                try:
                    client.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    client.kill()
                    client.wait()
            subprocess.run([*cmd, "down", "-v", "--timeout", "5"], check=True)


if __name__ == "__main__":
    main()
