# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai exécuté dans le pilote, sans dépendance au code de simulation."""
import math
import socket
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def verifier_reseau():
    # Lire les routes effectives, sans tenter la moindre connexion vers l'extérieur.
    for ligne in Path("/proc/net/route").read_text().splitlines()[1:]:
        champs = ligne.split()
        if champs[0] != "lo" and champs[1] == "00000000":
            raise ValueError("Route par défaut IPv4")
    ipv6 = Path("/proc/net/ipv6_route")
    if ipv6.exists():
        for ligne in ipv6.read_text().splitlines():
            champs = ligne.split()
            if champs[-1] != "lo" and champs[1] == "00":
                raise ValueError("Route par défaut IPv6")
    print("Aucune route par défaut IPv4 ou IPv6")


def positions(nom):
    # Le caster renvoie ICY puis du RTCM3. Pour chaque 1005 ou 1006, lire les trois
    # coordonnées ECEF signées de 38 bits en dixièmes de mm (champs DF025 à DF027).
    with socket.create_connection(("127.0.0.1", 2101), timeout=4) as connexion:
        connexion.sendall(f"GET /FICTIF-{nom} HTTP/1.0\r\nUser-Agent: NTRIP FICTIF-ESSAI\r\n\r\n".encode())
        with connexion.makefile("rb") as flux:
            if not flux.readline(128).startswith(b"ICY 200"):
                return
            while flux.readline(1024) not in (b"\r\n", b"\n", b""):
                pass
            while True:
                entete = flux.read(3)
                if len(entete) < 3:
                    return
                if entete[0] != 0xd3:
                    raise ValueError("Préambule RTCM inattendu")
                taille = int.from_bytes(entete[1:], "big") & 1023
                bloc = flux.read(taille + 3)
                if len(bloc) != taille + 3:
                    return
                if int.from_bytes(bloc[:2], "big") >> 4 in (1005, 1006):
                    xyz = []
                    for debut in (4, 9, 14):
                        brut = int.from_bytes(bloc[debut:debut + 5], "big") & ((1 << 38) - 1)
                        xyz.append((brut - (1 << 38) if brut >= 1 << 37 else brut) / 10000)
                    yield xyz


def suivre(nom):
    fin = time.monotonic() + 175
    points = []
    while time.monotonic() < fin:
        try:
            for p in positions(nom):
                if time.monotonic() >= fin:
                    break
                if points and math.dist(points[-1], p) < 0.001:
                    continue
                points.append(p)
                distances = [round(math.dist(a, b), 3) for a, b in zip(points, points[1:])]
                if (nom == "B" and len(distances) >= 5 and all(0.109 < m < 0.113 for m in distances[-5:])
                        and all(b[2] > a[2] for a, b in zip(points[-6:], points[-5:]))):
                    print("Dérive fictive, cinq pas reçus (m)", distances[-5:])
                    return
                if (nom == "C" and len(distances) >= 2 and all(11 < m < 11.2 for m in distances[-2:])
                        and points[-2][2] > points[-1][2] and math.dist(points[-3], points[-1]) < 0.001):
                    print("Saut fictif et retour (m)", distances[-2:])
                    return
        except (ConnectionError, TimeoutError):
            pass  # reconnexion de la source à chaque nouvelle position
        time.sleep(0.5)
    raise ValueError(f"FICTIF-{nom}, séquence incomplète sur {len(points)} positions distinctes")


verifier_reseau()
with ThreadPoolExecutor(2) as groupe:
    list(groupe.map(suivre, "BC"))
