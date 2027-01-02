#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai fonctionnel autonome. Utilise seulement le projet créé par lancer.py."""
import json
import math
import re
import subprocess
import sys
import time
from http.client import HTTPConnection

from lancer import DOCKER, ICI, PORT, commande


def exiger(condition, message):
    if not condition:
        raise AssertionError(message)


def lire(*arguments):
    return subprocess.check_output(arguments, text=True, timeout=15).strip()


def etat():
    connexion = HTTPConnection("127.0.0.1", PORT, timeout=3)
    try:
        connexion.request("GET", "/etat")
        reponse = json.load(connexion.getresponse())
        exiger(set(reponse) == {"bases", "rovers", "actualisation", "releve"}, "État local inattendu")
        exiger((reponse["bases"], reponse["rovers"], reponse["actualisation"]) == (6, 3, False),
               "Retour à six bases et trois rovers")
        return reponse["releve"]
    finally:
        connexion.close()


def isolation(cmd, projet):
    ids = lire(*cmd, "ps", "-q").split()
    exiger(len(ids) == 6, "Six conteneurs attendus")
    pilote = lire(*cmd, "ps", "-q", "pilote")
    reseau = json.loads(lire(*DOCKER, "network", "inspect", projet + "_fictif"))[0]
    exiger(reseau["Internal"] and list(reseau["Containers"]) == [pilote], "Réseau interne unique")
    exiger(reseau["Options"]["com.docker.network.bridge.gateway_mode_ipv4"] == "isolated", "Pont isolé")
    for conteneur in json.loads(lire(*DOCKER, "inspect", *ids)):
        hote = conteneur["HostConfig"]
        exiger(not hote["PortBindings"] and not hote["Privileged"], "Port publié ou privilèges")
        if conteneur["Id"] != pilote:
            exiger(hote["NetworkMode"] == "container:" + pilote, "Espace réseau différent")
        for montage in conteneur["Mounts"]:
            if montage["Type"] == "bind":
                exiger(not montage["RW"] and montage["Destination"] in ("/pilote.py", "/simulation.sh"),
                       "Montage de l'hôte inattendu")
            elif montage["Type"] == "volume":
                exiger(montage["Name"] == projet + "_etat", "Volume étranger")
            else:
                exiger(montage["Type"] == "tmpfs", "Montage persistant")
    print("Six services fictifs, un réseau interne isolé, aucun port publié ni dossier de données de l’hôte")
    for chemin in ("/api/v1/bases", "/pilote.py", "/fictif/config"):
        connexion = HTTPConnection("127.0.0.1", PORT, timeout=3)
        try:
            connexion.request("GET", chemin)
            exiger(connexion.getresponse().status == 404, "Accès hors de la vue locale")
        finally:
            connexion.close()
    print("La vue locale ne publie ni les API du Hub ni la configuration")


def mesures():
    coupure = reprise = banc = rovers = toutes = False
    fin = time.monotonic() + 120
    while time.monotonic() < fin:
        d = etat()
        if d:
            exiger(set(d) == {"ages", "rovers", "banc"}, "Champs publics inattendus")
            ages = d["ages"]
            exiger(set(ages) == {"FICTIF-" + n for n in ("A", "B", "C", "R1", "R2", "R3")}, "Bases")
            toutes |= all(age is not None and age < 6 for age in ages.values())
            a = ages["FICTIF-A"]
            coupure |= a is not None and a >= 18
            reprise |= coupure and a == 0
            rovers |= len(d["rovers"]) == 3 and all(n and n > 0 for n in d["rovers"])
            if len(d["banc"]) == 3:
                attendu = [(-0.01, 0), (0, 0.01), (0.01, -0.01)]
                for i, p in enumerate(attendu, 1):
                    exiger(math.dist(d["banc"][f"FICTIF-R{i}"], p) < 0.0002, "Écart du banc")
                banc = True
            if toutes and reprise and banc and rovers:
                print("Six sources reçues, trois rovers alimentés, positions du banc, coupure et reprise vérifiées")
                return
        time.sleep(1)
    raise AssertionError(f"Relevés incomplets ({toutes=}, {coupure=}, {reprise=}, {banc=}, {rovers=})")


def main():
    if sys.argv[1:] and (sys.argv[1] != "--reglages" or len(sys.argv) > 3):
        sys.exit("Usage : essai.py [--reglages [dossier-des-captures]]")
    tailles = len(sys.argv) > 1
    desactive = commande("rtkc-fictif-eteint")[:-2]
    exiger(not lire(*desactive, "config", "--services"), "Profil actif sans demande")
    print("Aucun service hors profil demo")
    lancement = [sys.executable, "-B", str(ICI / "lancer.py")]
    if tailles:
        lancement.extend(["--bases", "6", "--rovers", "0"])
    app = subprocess.Popen(lancement, stdout=subprocess.PIPE, text=True)
    sonde = None
    try:
        debut = app.stdout.readline().strip()
        exiger(re.fullmatch(r"Projet fictif rtkc-fictif-[0-9a-f]{16}", debut), "Projet absent")
        projet = debut.split()[-1]
        cmd = commande(projet)
        for _ in range(90):
            exiger(app.poll() is None, "Démarrage interrompu")
            if len(lire(*cmd, "ps", "--status", "running", "-q").split()) == 6:
                break
            time.sleep(1)
        isolation(cmd, projet)
        if tailles:
            subprocess.run(["node", str(ICI / "ecrans.cjs"), "--reglages", *sys.argv[2:]],
                           check=True, timeout=360)
            isolation(cmd, projet)
            etat()
        with (ICI / "verifier_flux.py").open("rb") as code:
            sonde = subprocess.Popen([*cmd, "exec", "-T", "pilote", "python", "-u", "-I", "-"], stdin=code)
        mesures()
        exiger(sonde.wait(timeout=200) == 0, "Contrôle des trames")
    finally:
        if app.poll() is None:
            app.terminate()
        exiger(app.wait(timeout=65) == 0, "Arrêt du projet")
        if sonde:
            sonde.wait(timeout=10)
    for nature in ("container", "network", "volume"):
        reste = lire(*DOCKER, nature, "ls", *(["-a"] if nature == "container" else []),
                      "-q", "--filter", "label=com.docker.compose.project=" + projet)
        exiger(not reste, "Ressources restantes du projet " + nature)
    print("Arrêt vérifié, aucun conteneur, réseau ou volume du projet")


if __name__ == "__main__":
    main()
