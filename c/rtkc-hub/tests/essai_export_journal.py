# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Vrai processus, répertoires jetables et collecteur factice en boucle locale."""

import argparse
from http.server import BaseHTTPRequestHandler
import json
from pathlib import Path
import socket
from socketserver import TCPServer
import subprocess
import tempfile
import threading
import time


def lignes(n):
    return "".join(json.dumps({
        "origin": "hub", "count": i, "level": "warning" if i % 2 else "error",
        "code": "rtkc_hub::db" if i % 2 else "secret-exemple",
        "message": "secret-exemple", "context": {"position": "48.123456,2.123456"},
    }) + "\n" for i in range(1, n + 1))


class Collecteur(TCPServer):
    def __init__(self):
        super().__init__(("127.0.0.1", 0), Requete)
        self.port = str(self.server_address[1])
        self.mode = "normal"
        self.lots = []
        self.stock = {}
        self.doublons = 0
        self.erreurs = []
        self.recu = threading.Event()
        self.suite = threading.Event()

    def enregistrer(self, flux, lot):
        assert len(flux) == 32 and 1 <= len(lot) <= 64
        numeros = [e["numero"] for e in lot]
        assert numeros == list(range(numeros[0], numeros[-1] + 1))
        for e in lot:
            assert set(e) == {"numero", "ajoute", "code", "count", "level"}
            assert e["code"] in ("rtkc_hub::db", "autre") and e["ajoute"] > 0
            cle = flux, e["numero"]
            if cle in self.stock:
                assert self.stock[cle] == e
                self.doublons += 1
            self.stock[cle] = e
        self.lots.append((flux, numeros[0], numeros[-1]))
        return numeros[-1]


class Requete(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        s = self.server
        try:
            assert self.path == "/journal"
            assert self.headers["Host"] == "127.0.0.1:" + s.port
            assert self.headers["Content-Type"] == "application/json"
            corps = self.rfile.read(int(self.headers["Content-Length"]))
            assert b"secret-exemple" not in corps and b"48.123456" not in corps
            j = json.loads(corps)
            assert set(j) == {"flux", "evenements"}
            flux = j["flux"]
            fin = s.enregistrer(flux, j["evenements"])
            if s.mode == "perte" and fin == 128:
                return  # Le collecteur a enregistré le lot, la réponse est perdue.
            if s.mode == "coupure" and fin == 192:
                s.recu.set()
                assert s.suite.wait(10)
                return
            code = {"erreur": 503, "redirection": 307}.get(s.mode, 200)
            reponse = {"flux": "x" if s.mode == "flux" else flux,
                       "acquitte": fin + (s.mode == "numero")}
            donnees = json.dumps(reponse).encode()
            if s.mode == "vide":
                donnees = b""
            if s.mode == "long":
                donnees += b" " * 300
            self.send_response(code)
            if code == 307:
                self.send_header("Location", "http://127.0.0.1:" + s.port + "/journal")
            self.send_header("Content-Length", str(len(donnees)))
            self.end_headers()
            self.wfile.write(donnees)
        except Exception as exc:
            s.erreurs.append(exc)
            raise


def essai(binaire, s, racine, panne):
    dossier = racine / "file"
    dossier.mkdir(mode=0o700)
    fichier = dossier / "journal.json"

    def commande(action, *args, entree="", attendu=0):
        proc = subprocess.run([binaire, action, dossier, *args], input=entree, text=True,
                              capture_output=True, timeout=15)
        assert proc.returncode == attendu, (action, proc.returncode, proc.stderr, proc.stdout)
        assert "secret-exemple" not in proc.stdout + proc.stderr
        assert not s.erreurs, s.erreurs
        return json.loads(proc.stdout) if proc.stdout else None

    for valeur in ("localhost", "http://127.0.0.1", "127.0.0.1", "+1", " 1", "0", "65536", ""):
        commande("envoyer", valeur, attendu=2)
    commande("etat", attendu=1)
    assert not fichier.exists() and not s.lots
    etat = commande("importer", entree=lignes(1000))
    flux = etat["flux"]
    assert etat["en_attente"] == 1000 and etat["capacite"] == 1024
    assert etat["dernier"] == 1000 and etat["livres"] == etat["expires"] == 0
    assert fichier.stat().st_mode & 0o777 == 0o600
    assert "secret-exemple" not in fichier.read_text() and "48.123456" not in fichier.read_text()
    assert not s.lots

    # Refus atomique, y compris si plusieurs lignes étaient valides.
    for indice, mauvais in enumerate([
        lignes(25), lignes(1) + "{", "a" * 8193, lignes(1).replace('"hub"', '"station"'),
        lignes(1).replace('"warning"', '"info"'), lignes(1).replace('"count": 1', '"count": -1'),
        lignes(1).replace('"count": 1', '"count": 1, "count": 2'),
    ], 1):
        etat = commande("importer", entree=mauvais, attendu=4)
        assert etat["refus"] == indice and etat["dernier"] == etat["en_attente"] == 1000
    assert not s.lots

    # Collecteur absent : port local réservé sans écoute, pour un refus de connexion déterministe.
    # Sept tentatives, chacune par un nouveau processus qui ne garde aucune horloge de l'une à
    # l'autre : rien n'est perdu ni livré, chaque échec est compté. Avec --panne-60s, les mêmes
    # tentatives sont espacées de 10 s pour couvrir 60 s d'absence.
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        avant_panne = fichier.read_bytes()
        debut_ns = time.monotonic_ns()
        debut = debut_ns / 1e9
        for tentative in range(7):
            if panne:
                time.sleep(max(0, debut + 10 * tentative - time.monotonic()))
            etat = commande("envoyer", str(reserve.getsockname()[1]), attendu=3)
            assert etat["en_attente"] == 1000 and etat["livres"] == 0
            assert etat["echecs"] == tentative + 1 and not s.lots
            assert etat["dernier"] == 1000 and etat["acquitte"] == etat["expires"] == 0
        apres_panne = json.loads(fichier.read_text())
        assert apres_panne["attente"] == json.loads(avant_panne)["attente"]
        assert len(apres_panne["attente"]) == 1000
        if panne:
            assert time.monotonic() - debut >= 60
    if panne:
        print(json.dumps({"debut_panne_ns": debut_ns, "duree_s": 60, "maximum": 1000}))
    else:
        print("Collecteur absent : 7 refus de connexion, 1 000 événements gardés, 0 livré.")
    s.mode = "perte"
    etat = commande("envoyer", s.port, attendu=3)
    assert etat["echecs"] == 8 and etat["acquitte"] == 64 and etat["en_attente"] == 936
    assert commande("etat") == etat
    assert s.lots == [(flux, 1, 64), (flux, 65, 128)]
    s.mode = "coupure"
    with subprocess.Popen([binaire, "envoyer", dossier, s.port], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as processus:
        try:
            assert s.recu.wait(6), "Le troisième lot n'a pas été reçu"
            commande("etat", attendu=1)  # verrou durant l'envoi
        finally:
            processus.kill()
            processus.communicate(timeout=5)
            s.suite.set()
    etat = commande("etat")
    assert etat["acquitte"] == 128 and etat["en_attente"] == 872
    s.mode = "normal"
    etat = commande("envoyer", s.port)
    assert etat["en_attente"] == etat["expires"] == etat["plus_ancien"] == 0
    assert etat["livres"] == etat["acquitte"] == 1000
    assert list(s.stock) == [(flux, i) for i in range(1, 1001)]
    for (_, numero), e in s.stock.items():
        assert e["count"] == numero and e["level"] == ("warning" if numero % 2 else "error")
        assert e["code"] == ("rtkc_hub::db" if numero % 2 else "autre")
    assert s.doublons == 128
    assert commande("envoyer", s.port) == etat and len(s.lots) == 18
    print("1 000 reçus, 0 perte, 128 répétitions écartées après réponse perdue et arrêt brutal.")

    commande("importer", entree=lignes(1))
    for indice, mode in enumerate(("flux", "numero", "vide", "erreur", "redirection", "long"), 1):
        s.mode = mode
        etat = commande("envoyer", s.port, attendu=3)
        assert len(s.lots) == 18 + indice and etat["echecs"] == 8 + indice
        assert etat["acquitte"] == 1000 and etat["en_attente"] == 1
    s.mode = "normal"
    assert commande("envoyer", s.port)["acquitte"] == 1001

    # Plafond exact, vieillissement simulé et contrôle des données lues sur disque.
    etat = commande("importer", entree=lignes(1024))
    assert etat["en_attente"] == etat["capacite"] == 1024
    assert commande("importer", entree=lignes(1), attendu=4)["dernier"] == 2025
    sauvegarde = json.loads(fichier.read_text())
    sauvegarde["attente"][0]["message"] = "secret-exemple"
    fichier.write_text(json.dumps(sauvegarde))
    avant = len(s.lots)
    commande("envoyer", s.port, attendu=1)
    assert len(s.lots) == avant
    del sauvegarde["attente"][0]["message"]
    for e in sauvegarde["attente"][:-1]:
        e["ajoute"] = int(time.time()) - 86401
    fichier.write_text(json.dumps(sauvegarde))
    etat = commande("etat")
    assert etat["expires"] == 1023 and etat["en_attente"] == 1
    assert len(json.loads(fichier.read_text())["attente"]) == 1
    etat = commande("envoyer", s.port)
    assert s.lots[-1] == (flux, 2025, 2025) and etat["livres"] == 1002
    assert etat["expires"] == 1023 and etat["en_attente"] == 0
    print("Plafond, refus, confidentialité, accusés invalides et expiration vérifiés.")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--c", type=Path, required=True)
    parser.add_argument("--panne-60s", action="store_true")
    args = parser.parse_args()
    with Collecteur() as serveur, tempfile.TemporaryDirectory() as dossier:
        fil = threading.Thread(target=serveur.serve_forever)
        fil.start()
        try:
            essai(args.c.resolve(), serveur, Path(dossier), args.panne_60s)
        finally:
            serveur.shutdown()
            fil.join()


if __name__ == "__main__":
    main()
