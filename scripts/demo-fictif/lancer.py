#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vue locale du profil demo. Aucune publication de port du réseau fictif."""
import argparse
import json
import os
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


def valider(bases, rovers):
    # JSON distingue un entier d'un booléen et d'un nombre à virgule.
    if type(bases) is not int or not 6 <= bases <= 50:
        raise ValueError("Nombre entier de bases attendu entre 6 et 50.")
    if type(rovers) is not int or not 0 <= rovers <= 200:
        raise ValueError("Nombre entier de rovers attendu entre 0 et 200.")
    return bases, rovers


def options(arguments):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--bases", type=int, default=6, help="6 à 50 bases fictives (6 par défaut)")
    parser.add_argument("--rovers", type=int, default=3, help="0 à 200 rovers fictifs (3 par défaut)")
    args = parser.parse_args(arguments)
    try:
        return valider(args.bases, args.rovers)
    except ValueError as exc:
        parser.error(str(exc))


def objet(paires):
    champs = dict(paires)
    if len(paires) != 2 or set(champs) != {"bases", "rovers"}:
        raise ValueError("Deux champs requis sans doublon")
    return champs


class Etat:
    """Un seul changement à la fois. Seul le fil principal agit sur Compose."""
    def __init__(self, taille):
        self.taille = taille
        self.jeton = secrets.token_urlsafe(32)
        self.verrou = threading.Lock()
        self.relancer = threading.Event()
        self.actualisation = False
        self.dernier = None
        self.date = 0

    def demander(self, taille):
        with self.verrou:
            if self.actualisation:
                return 409
            if self.taille == taille:
                return 200
            self.taille = taille
            self.dernier = None
            self.actualisation = True
            self.relancer.set()
            return 202

    def publier(self, taille, releve):
        with self.verrou:
            if self.taille != taille or self.relancer.is_set():
                return
            if self.actualisation and not (releve and any(a == 0 for a in releve["ages"].values())):
                return
            self.actualisation = False
            self.dernier = releve
            self.date = time.monotonic()

    def lire(self):
        with self.verrou:
            bases, rovers = self.taille
            return dict(bases=bases, rovers=rovers, actualisation=self.actualisation,
                        releve=self.dernier if time.monotonic() - self.date < 6 else None)


class Vue(BaseHTTPRequestHandler):
    timeout = 5

    def log_message(self, *args):
        pass

    def local(self, ecriture=False):
        hote = f"127.0.0.1:{self.server.server_port}"
        origines = self.headers.get_all("Origin", [])
        return (self.headers.get_all("Host") == [hote] and
                (origines == ["http://" + hote] or (not ecriture and not origines)))

    def repondre(self, code, contenu=b"", mime="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", mime + "; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Content-Security-Policy", "default-src 'self'; img-src data:; frame-ancestors 'none'; base-uri 'none'")
        self.send_header("Content-Length", str(len(contenu)))
        self.end_headers()
        self.wfile.write(contenu)

    def do_GET(self):
        if not self.local():
            return self.repondre(403)
        if self.path == "/etat":
            return self.repondre(200, json.dumps(self.server.etat.lire()).encode())
        if self.path not in FICHIERS:
            return self.repondre(404)
        mime, fichier = FICHIERS[self.path]
        contenu = fichier.read_bytes()
        if self.path == "/":
            contenu = contenu.replace(b"{{session}}", self.server.etat.jeton.encode())
        self.repondre(200, contenu, mime)

    def do_POST(self):
        if self.path != "/reglages":
            return self.repondre(404)
        jetons = self.headers.get_all("X-Session", [])
        if (not self.local(ecriture=True) or len(jetons) != 1 or not jetons[0].isascii()
                or not secrets.compare_digest(jetons[0], self.server.etat.jeton)):
            return self.repondre(403)
        longueurs = self.headers.get_all("Content-Length", [])
        if (self.headers.get_all("Content-Type") != ["application/json"] or "Transfer-Encoding" in self.headers
                or len(longueurs) != 1 or not longueurs[0].isdecimal() or len(longueurs[0]) > 2
                or not 1 <= int(longueurs[0]) <= 64):
            return self.repondre(400)
        try:
            taille = int(longueurs[0])
            donnees = self.rfile.read(taille)
            if len(donnees) != taille:
                return self.repondre(400)
            champs = json.loads(donnees.decode("utf-8"), object_pairs_hook=objet)
            if not isinstance(champs, dict):
                return self.repondre(400)
            demande = valider(**champs)
        except (ValueError, TimeoutError):
            return self.repondre(400)
        self.repondre(self.server.etat.demander(demande))


def recevoir(lignes, etat, taille):
    for ligne in lignes:
        if ligne.startswith(b"FICTIF "):
            etat.publier(taille, json.loads(ligne[7:]))


def session(cmd, etat, arret):
    with etat.verrou:
        taille = etat.taille
        etat.relancer.clear()
    environnement = dict(os.environ, DEMO_BASES=str(taille[0]), DEMO_ROVERS=str(taille[1]))
    client = subprocess.Popen([*cmd, "up", "--no-build", "--pull", "never", "--no-color",
                               "--no-log-prefix", "--abort-on-container-exit", "--attach", "pilote"],
                              stdout=subprocess.PIPE, start_new_session=True, env=environnement)
    lecture = threading.Thread(target=recevoir, args=(client.stdout, etat, taille), daemon=True)
    lecture.start()
    try:
        while not arret.is_set() and not etat.relancer.wait(0.25):
            if client.poll() is not None or not lecture.is_alive():
                sys.exit("Arrêt imprévu de la démonstration fictive.")
    finally:
        if client.poll() is None:
            client.terminate()
            try:
                client.wait(timeout=20)
            except subprocess.TimeoutExpired:
                client.kill()
                client.wait()
        subprocess.run([*cmd, "down", "-v", "--timeout", "5"], check=True, env=environnement)
        lecture.join(timeout=3)
        if lecture.is_alive():
            sys.exit("Le relevé précédent ne s’est pas arrêté.")


def main():
    etat = Etat(options(sys.argv[1:]))
    projet = "rtkc-fictif-" + secrets.token_hex(8)
    cmd = commande(projet)
    arret = threading.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: arret.set())
    # Réserver la boucle locale avant toute création de ressource Docker.
    with ThreadingHTTPServer(("127.0.0.1", PORT), Vue) as vue:
        vue.etat = etat
        print(f"Projet fictif {projet}", flush=True)
        threading.Thread(target=vue.serve_forever, daemon=True).start()
        print(f"Démonstration fictive http://127.0.0.1:{PORT}/ · Ctrl+C pour arrêter", flush=True)
        try:
            while not arret.is_set():
                session(cmd, etat, arret)
        finally:
            vue.shutdown()


if __name__ == "__main__":
    main()
