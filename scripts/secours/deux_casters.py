#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Deux processus jetables sur 127.0.0.1. La décision de reconnexion appartient au client."""
import argparse
import contextlib
import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def exiger(condition, message):
    if not condition:
        raise RuntimeError(message)


def arreter(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise RuntimeError("délai d’arrêt dépassé")


@contextlib.contextmanager
def noeud(s, binaire, port):
    with tempfile.TemporaryDirectory(prefix="secours-ntrip-") as dossier:
        config = s.config_filtre("").replace(f"port: {s.PORT + 3}\n", f"port: {port}\n")
        fichiers = [("caster.yaml", config), ("sourcetable.dat", s.SOURCETABLE),
                    ("source.auth", s.AUTH)]
        proc = s.lancer(str(binaire), [], dossier, fichiers, port)
        with proc.sortie, contextlib.ExitStack() as fin:
            fin.callback(arreter, proc)
            exiger(proc.poll() is None, "démarrage impossible")
            with s.cnx(port) as source:
                source.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
                reponse, etat = s.lire(source, 2, jusqua=b"\r\n\r\n")
                exiger(etat == "OK" and s.tete(reponse) == "ICY 200 OK", "source refusée")
                yield proc, source


def abonner(s, pile, port):
    client = pile.enter_context(s.cnx(port))
    client.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    donnees, etat = s.lire(client, 2, jusqua=b"\r\n\r\n")
    exiger(etat == "OK" and s.tete(donnees) == "HTTP/1.1 200 OK", "abonnement refusé")
    return client


def correction(s, rang):
    """Vecteur 1077 d’une cellule, daté par son rang dans le scénario."""
    return observation(s, 1000 * rang)


def observation(s, tow_ms, msm=7, station=23, distance=70):
    champs = [(1070 + msm, 12), (station, 12), (tow_ms, 30), (0, 19), (1 << 60, 64),
              (1 << 30, 32), (1, 1), (distance, 8), (0, 108 if msm == 7 else 58)]
    bits = "".join(f"{n:0{largeur}b}" for n, largeur in champs)
    taille = (len(bits) + 7) // 8
    bloc = b"\xd3" + taille.to_bytes(2, "big") + int(bits.ljust(8 * taille, "0"), 2).to_bytes(taille, "big")
    return bloc + s.crc24q(bloc).to_bytes(3, "big")


def confirmer(s, base, clients, rang):
    message = correction(s, rang)
    base.sendall(message)
    for client in clients:
        lu, etat = s.lire(client, 2, n=len(message))
        exiger(etat == "OK" and lu == message, f"correction {rang} absente ou ancienne")
    return time.monotonic_ns()


def exercice(s, binaire):
    a, b = s.PORT + 7, s.PORT + 8
    with noeud(s, binaire, a) as (primaire, gauche), noeud(s, binaire, b) as (secondaire, droite), \
            contextlib.ExitStack() as clients:
        anciens = [abonner(s, clients, a) for _ in range(3)]
        confirmer(s, gauche, anciens, 1)
        # Admission sur B. Une seconde connexion témoin reçoit avant de libérer l’ancienne.
        nouveaux = [abonner(s, clients, b) for _ in range(3)]
        confirmer(s, droite, nouveaux, 2)
        confirmer(s, gauche, anciens, 2)
        for client in anciens:
            client.close()
        arreter(primaire)
        exiger(primaire.returncode == 0, "arrêt planifié incomplet")
        confirmer(s, droite, nouveaux, 3)

        # Remise en route de A. La réception témoin valide le secours avant l’incident.
        with noeud(s, binaire, a) as (retour, remplacement):
            temoin = abonner(s, clients, a)
            confirmer(s, remplacement, [temoin], 4)
            dernier = confirmer(s, droite, nouveaux, 4)
            # Panne limitée au processus B créé par ce banc, jamais à un PID fourni.
            secondaire.kill()
            secondaire.wait(timeout=5)
            repris = []
            for client in nouveaux:
                reste, etat = s.lire(client, 2, n=1)
                exiger(etat == "EOF" and not reste, "ancienne session encore active")
                client.close()
                time.sleep(0.05)
                repris.append(abonner(s, clients, a))
            premier = confirmer(s, remplacement, [temoin, *repris], 5)
            exiger(retour.poll() is None, "secours arrêté")
            return dict(essai="secours", ok=True, rovers=len(repris),
                        reprise_groupe_ms=round((premier - dernier) / 1e6, 3),
                        maintenance=True, reconnexions=len(repris))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("preparation", type=Path)
    p = parser.parse_args().preparation.resolve()
    sys.path.insert(0, str(p / "tests"))
    import service as s

    try:
        resultat = exercice(s, p / "build/test/caster")
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as exc:
        resultat = dict(essai="secours", ok=False, erreur=str(exc))
    print(json.dumps(resultat, ensure_ascii=False))
    return 0 if resultat["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
