#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Régressions sur le caster préparé. Uniquement des sources locales synthétiques."""

import sys
import time
from pathlib import Path

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(racine / "tests"))
import service as s

cas = {}


def source(i):
    sock = s.cnx(s.PORT + 3)
    mdp = ("un", "deux")[i - 1]
    sock.sendall(f"SOURCE mdp-essai-{mdp} /BASE{i}\r\n\r\n".encode())
    assert s.lire(sock, jusqua=b"\r\n\r\n")[0].startswith(b"ICY 200 OK")
    return sock


def client(mp="NEAR"):
    sock = s.cnx(s.PORT + 3)
    gga = s.gga_vbs(48.85, 2.35).decode().strip()
    sock.sendall((f"GET /{mp} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                  f"Ntrip-GGA: {gga}\r\n\r\n").encode())
    assert s.tete(s.lire(sock, jusqua=b"\r\n\r\n")[0]) == "HTTP/1.1 200 OK"
    return sock


def exact(r, attendu, nom, delai=1):
    d, _ = s.lire(r, delai, n=len(attendu))
    s.verifie(d == attendu, f"{nom} ({len(d)}/{len(attendu)} octets)")


def filtre(travail, proc):
    with source(1) as a, client("NEAR4") as r:
        m = s.msm_essai
        debut = m(1077, True)
        garde = m(1074, True)
        for nom, fin, attendu in [
            ("sans fin", b"", b""),
            ("station différente", m(1094, False, station=8), b""),
            ("BeiDou décalé", m(1127, False, epoch=109457), m(1124, False, epoch=109457)),
            ("GLONASS décalé", m(1087, False), m(1084, False)),
            ("fin illisible", s.trame(1077, 6), b""),
            ("hors trame", b"xyz", b""),
            ("fin classique", s.trame(1012, 20), s.trame(1012, 20)),
            ("fin perdue", m(1077, False, epoch=124456), m(1074, False, epoch=124456)),
            ("CRC faux", debut[:-1] + bytes([debut[-1] ^ 1]), b""),
            ("fin réellement filtrée", m(1094, False), None),
        ]:
            a.sendall(debut + fin)
            exact(r, garde + attendu if attendu is not None else m(1074, False), nom, 0.65)
        # Davantage de données que la limite du tampon, avec un lecteur actif.
        for i in range(5):
            try:
                a.sendall(debut * 96)
                exact(r, garde * 96, f"rafale DF393, lot {i}", 1)
            except OSError:
                s.verifie(False, "coupure de la source pendant la rafale")
                break


cas["filtre"] = (s.config_filtre(s.FILTRE_NEAR4.replace("1005,1006", "1012,1005,1006")),
                 s.SOURCETABLE_FILTRE, s.PORT + 3, filtre)


def transparent(travail, proc):
    with source(1) as a, client("NEAR4") as r:
        fragment = s.msm_essai(1077, True)
        a.sendall(fragment)
        exact(r, fragment, "tous les MSM passent sans attendre une fin", 0.14)


types = ",".join(str(10 * k + m) for k in range(107, 114) for m in range(1, 8))
cas["transparent"] = (s.config_filtre(f"rtcm_filter:\n  - apply: NEAR4\n    pass: {types}\n"),
                      s.SOURCETABLE_FILTRE, s.PORT + 3, transparent)


def main():
    for nom in sys.argv[2:] or cas:
        config, table, port, scenario = cas[nom]
        fichiers = [("caster.yaml", config), ("sourcetable.dat", table), ("source.auth", s.AUTH)]
        s.executer(str(racine / "build/test/caster"), [], nom, fichiers, port, scenario, [])
        print(nom, s.nb, s.echecs, flush=True)
    sys.exit(bool(s.echecs))


if __name__ == "__main__":
    main()
