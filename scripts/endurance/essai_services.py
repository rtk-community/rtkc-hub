#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Coupures contrôlées du Hub et de PostgreSQL, uniquement sur une pile locale jetable."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import contextlib
from io import BytesIO
import json
import os
from pathlib import Path
import signal
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc
import pile
from controle_rover import analyser, lire
from mesure import Flux
from vecteurs_rover import observation, reference

POINT = "TEMOIN"
PAS = 0.050


def ouvrir(p, sorties):
    jeton = pile.api("/api/v1/auth/login", dict(username="admin", password=p.env["ADMIN_PASSWORD"]))["token"]
    base = pile.api("/api/v1/bases", dict(mountpoint=POINT, lat=45.0, lon=3.0), jeton)
    mdp = base["source_credentials"]["password"]
    p.comptes[POINT] = p.comptes["END1"]
    source = sorties.enter_context(socket.create_connection((pile.IP, pile.SOURCE), timeout=3))
    source.sendall(f"SOURCE {mdp} /{POINT}\r\n\r\n".encode("ascii"))
    reponse = bytearray()
    while b"\r\n\r\n" not in reponse:
        bloc = source.recv(1024)
        if not bloc or len(reponse) + len(bloc) > 4096:
            raise RuntimeError("réponse de la source incomplète")
        reponse.extend(bloc)
    if not reponse.startswith(b"ICY 200 "):
        raise RuntimeError("ouverture de la base synthétique refusée")
    client = sorties.enter_context(banc.connecter(p, POINT))
    # Le premier compte garde sa session. Les ouvertures suivantes ont leur propre compte.
    p.comptes[POINT] = p.comptes["END2"]
    return source, client


def alimenter(source, envoyees, fin):
    position = reference()
    source.sendall(position)
    envoyees.append(position)
    while not fin.is_set():
        tow = (time.time_ns() // 1000000 - 315964800000 + 18000) % 604800000
        trame = observation(tow)
        source.sendall(trame)
        envoyees.append(trame)
        fin.wait(PAS)


class Admissions:
    """Ralentir les nouvelles tentatives, sans fermer une connexion existante."""

    def __init__(self):
        self.dernier = None
        self.prochain = 0.0
        self.intervalle = 0.125
        self.sains = 0

    def correction(self, instant):
        self.dernier = instant

    def autoriser(self, maintenant):
        if (self.dernier is None or maintenant - self.dernier > 0.250
                or maintenant < self.prochain):
            return False
        self.prochain = maintenant + self.intervalle
        return True

    def mesurer(self, debut, duree_ms):
        if duree_ms > 150:
            self.sains = 0
            self.intervalle = min(1.0, self.intervalle * 2)
        else:
            self.sains += 1
            if self.sains >= 3:
                self.intervalle = max(0.125, self.intervalle / 2)
                self.sains = 0
        self.prochain = debut + self.intervalle


def relever(client, capture, dates, fini, regulation):
    flux = Flux(time.monotonic())
    while not fini.is_set():
        try:
            bloc = client.recv(65536)
        except socket.timeout:
            continue
        if not bloc:
            raise RuntimeError("déconnexion du rover initial")
        maintenant = time.monotonic()
        capture.extend(bloc)
        dates.extend([maintenant] * len(bloc))
        avant = flux.dernier
        flux.lire(bloc, maintenant, time.time_ns() // 1000000 - 315964800000 + 18000)
        if flux.dernier != avant and flux.ages[-1] <= 250:
            regulation.correction(maintenant)
        if len(capture) > 1024 * 1024:
            raise RuntimeError("limite de capture")


def premiere(p, envoyees):
    """Valider une époque injectée après ouverture, même si le caster renvoie son cache."""
    debut = time.monotonic()
    with banc.connecter(p, POINT) as client:
        depart = len(envoyees)
        bloc = bytearray()
        client.settimeout(2)
        while len(bloc) < 8192 and time.monotonic() - debut < 3:
            lu = client.recv(4096)
            if not lu:
                break
            bloc.extend(lu)
            _, trames = lire(BytesIO(bloc))
            if any(trame in envoyees[depart:] for trame in trames):
                return round((time.monotonic() - debut) * 1000, 3)
    raise RuntimeError("aucune correction nouvelle sur la nouvelle session")


def admissions(p, envoyees, regulation, nombre=12):
    """Cadencer les ouvertures du groupe sans interrompre le rover existant."""
    delais = []
    limite = time.monotonic() + 25
    for _ in range(nombre):
        while not regulation.autoriser(debut := time.monotonic()):
            if debut >= limite:
                raise RuntimeError("admissions suspendues, flux non confirmé")
            time.sleep(0.010)
        delais.append(premiere(p, envoyees))
        regulation.mesurer(debut, delais[-1])
    return dict(admissions=len(delais), pire_premiere_ms=max(delais))


def couper(p, nom, envoyees):
    enfant = p.services[nom]
    if enfant.poll() is not None:
        raise RuntimeError("service déjà arrêté")
    # Seulement les processus enfants du dossier éphémère. Le cluster est dédié.
    enfant.send_signal(signal.SIGINT if nom == "postgres" else signal.SIGTERM)
    enfant.wait(timeout=45)
    del p.services[nom]
    debut = time.monotonic()
    depart = len(envoyees)
    premiere_ms = premiere(p, envoyees)
    time.sleep(5)
    fin = len(envoyees)
    terme = time.monotonic()
    p.lancer(nom, *enfant.args)
    if nom == "postgres":
        pile.attendre("PostgreSQL", lambda: p.sql("SELECT 1") == 1)
    pile.attendre("Hub et caster", pile.sain)
    if fin - depart < 80:
        raise RuntimeError("générateur interrompu pendant la panne")
    return dict(service=nom, indisponible_s=round(terme - debut, 3), produites=fin - depart,
                premiere_ms=premiere_ms, debut=depart, fin=fin, t0=debut, t1=terme)


def exercice(p):
    envoyees, dates, capture = [], [], bytearray()
    arret, fini = threading.Event(), threading.Event()
    regulation = Admissions()
    with contextlib.ExitStack() as sorties:
        source, client = ouvrir(p, sorties)
        client.settimeout(0.25)
        with ThreadPoolExecutor(max_workers=2) as groupe:
            lecture = groupe.submit(relever, client, capture, dates, fini, regulation)
            emission = groupe.submit(alimenter, source, envoyees, arret)
            try:
                time.sleep(0.5)
                charge = admissions(p, envoyees, regulation)
                incidents = [couper(p, nom, envoyees) for nom in ("hub", "postgres")]
                premiere(p, envoyees)
                time.sleep(0.5)
            finally:
                arret.set()
                try:
                    emission.result(timeout=5)
                    time.sleep(0.35)
                finally:
                    fini.set()
                    lecture.result(timeout=5)
    bilan = analyser(capture, envoyees, dates)
    qualite, recues = lire(BytesIO(capture))
    receptions = {}
    offset = 0
    if not qualite["octets_hors_trames"]:
        for trame in recues:
            offset += len(trame)
            receptions[trame] = dates[offset - 1]
    for coupure in incidents:
        debut, fin = coupure.pop("t0"), coupure.pop("t1")
        lots = envoyees[coupure.pop("debut"):coupure.pop("fin")]
        coupure["retrouvees"] = sum(t in recues for t in lots)
        coupure["lues_pendant"] = (sum(debut <= receptions.get(t, 0) <= fin for t in lots)
                                   if receptions else None)
    bilan.update(charge=charge, incidents=incidents, emises=len(envoyees) - 1,
                 services_retablis=pile.sain() and all(proc.poll() is None for proc in p.services.values()))
    bilan["conforme"] &= (bilan["services_retablis"] and bilan["reference_presente"]
                          and all(c["lues_pendant"] >= c["produites"] - 1 for c in incidents)
                          and bilan["trou_max_ms"] is not None and bilan["trou_max_ms"] <= 500)
    return bilan


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--pile-jetable", action="store_true", required=True)
    parser.parse_args()
    banc.verifier_reseau()
    if os.getuid() == 0:
        raise RuntimeError("compte non privilégié requis par PostgreSQL")
    with tempfile.TemporaryDirectory(prefix="rtkc-services-") as dossier:
        p = pile.Pile(Path(dossier))
        try:
            p.demarrer()
            bilan = exercice(p)
        finally:
            p.fermer()
    print(json.dumps(bilan, ensure_ascii=False))
    return int(not bilan["conforme"])


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        # Les arguments des sous-processus peuvent contenir des identifiants temporaires.
        sys.exit(str(exc) if isinstance(exc, RuntimeError) else type(exc).__name__)
