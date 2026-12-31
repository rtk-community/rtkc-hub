#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""VBS et filtre MSM mesurés sur le flux reçu du caster préparé, en boucle locale."""
import argparse
from contextlib import ExitStack
import json
from pathlib import Path
import select
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from controle_rover import analyser
from vecteurs_rover import observation, reference


def ouvrir(s, pile, port, requete, statut):
    sock = pile.enter_context(s.cnx(port))
    sock.sendall(requete)
    retour, etat = s.lire(sock, 2, jusqua=b"\r\n\r\n")
    if etat != "OK" or s.tete(retour) != statut:
        raise RuntimeError("ouverture NTRIP refusée")
    return sock


def capturer(rover, injecter):
    """Horloge d'émission indépendante du nombre d'octets reçus."""
    tampon, dates = bytearray(), []
    depart = time.monotonic()
    for rang in range(1, 41):
        injecter(rang)
        limite = depart + 0.05 * rang + (0.25 if rang == 40 else 0)
        while select.select([rover], [], [], max(0, limite - time.monotonic()))[0]:
            bloc = rover.recv(4096)
            if not bloc or len(tampon) > 65536:
                raise RuntimeError("flux interrompu ou excessif")
            tampon.extend(bloc)
            dates.extend([time.monotonic()] * len(bloc))
    return tampon, dates


def vbs(s, pile, plafond):
    port = s.PORT_VBS
    src = ouvrir(s, pile, port, b"SOURCE mdp-essai-deux /BASE2\r\n\r\n", "ICY 200 OK")
    pos = reference()
    src.sendall(pos)
    time.sleep(0.3)
    ecoute = pile.enter_context(s.ecoute_vbs())
    rover = pile.enter_context(s.rover_vbs_cas(port, 46.0))
    if not plafond:
        distant = pile.enter_context(ecoute.accept()[0])
        requete, etat = s.lire(distant, 2, jusqua=b"\r\n\r\n")
        if etat != "OK" or not requete.startswith(b"GET /"):
            raise RuntimeError("demande VBS manquante")
        distant.sendall(b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    trames = [observation(50 * i) for i in range(1, 41)]

    def envoyer(i):
        src.sendall(trames[i - 1])
        if not plafond and i <= 12:
            distant.sendall(trames[i - 1])
            if i == 12:
                distant.close()

    octets, dates = capturer(rover, envoyer)
    if plafond and select.select([ecoute], [], [], 0)[0]:
        raise RuntimeError("connexion supplémentaire au plafond")
    attendues = trames.copy()
    attendues.insert(0 if plafond else 12, pos)
    return analyser(octets, attendues, dates, hz=20, limite_ms=500)


def filtre(s, pile):
    port = s.PORT + 3
    src = ouvrir(s, pile, port, b"SOURCE mdp-essai-un /BASE1\r\n\r\n", "ICY 200 OK")
    gga = s.gga_vbs(48.85, 2.35).strip()
    requete = b"GET /NEAR4 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-GGA: " + gga + b"\r\n\r\n"
    rover = ouvrir(s, pile, port, requete, "HTTP/1.1 200 OK")

    def envoyer(i):
        src.sendall(observation(i * 50, suite=True) + observation(i * 50, numero=1094))

    octets, dates = capturer(rover, envoyer)
    return analyser(octets, [observation(i * 50, numero=1074) for i in range(1, 41)],
                    dates, hz=20, limite_ms=500)


def qualite(s, pile):
    port = s.PORT + 3
    src = ouvrir(s, pile, port, b"SOURCE mdp-essai-un /BASE1\r\n\r\n", "ICY 200 OK")
    rover = ouvrir(s, pile, port, b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n",
                   "HTTP/1.1 200 OK")
    sequence = []

    def envoyer(i):
        if i in (1, 13, 14, 15, 16):
            position = reference(1000 if 13 <= i <= 15 else 0)
            sequence.append(position)
            src.sendall(position)
        sequence.append(observation(i * 50, double=not 13 <= i <= 15))
        src.sendall(sequence[-1])

    octets, dates = capturer(rover, envoyer)
    resultat = analyser(octets, sequence, dates, hz=20, limite_ms=500)
    # Une séquence parfaite au transport peut rester dégradée pour l'utilisateur.
    resultat["alertes_attendues"] = ["GPS_L2", "position_annoncee"]
    return resultat


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("preparation", type=Path)
    base = parser.parse_args().preparation.resolve()
    import banc
    banc.verifier_reseau()
    sys.path.insert(0, str(base / "tests"))
    import service as s

    rapports = {}
    for nom, yaml, table, port in [
            ("vbs", s.CONFIG_VBS, s.SOURCETABLE, s.PORT_VBS),
            ("plafond", s.CONFIG_VBS_PLAFOND, s.SOURCETABLE, s.PORT_VBS),
            ("qualite", s.config_filtre(""), s.SOURCETABLE, s.PORT + 3),
            ("filtre", s.config_filtre(s.FILTRE_NEAR4), s.SOURCETABLE_FILTRE, s.PORT + 3)]:
        def mesurer(travail, proc):
            with ExitStack() as pile:
                if nom in ("filtre", "qualite"):
                    rapports[nom] = (filtre if nom == "filtre" else qualite)(s, pile)
                else:
                    rapports[nom] = vbs(s, pile, nom == "plafond")

        fichiers = [("caster.yaml", yaml), ("sourcetable.dat", table), ("source.auth", s.AUTH)]
        s.executer(str(base / "build/test/caster"), [], "suivi-" + nom, fichiers, port, mesurer, [])
    ok = (not s.echecs and len(rapports) == 4
          and all(r["corrections"] == 40 and r["alertes"] == r.get("alertes_attendues", [])
                  for r in rapports.values()))
    print(json.dumps(dict(conforme=ok, scenarios=rapports), ensure_ascii=False))
    return int(not ok)


if __name__ == "__main__":
    sys.exit(main())
