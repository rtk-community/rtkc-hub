#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Sonde du banc de pannes : les trois regards, relevés une fois par seconde.

  sonde.py releve  --caster 127.0.0.1:12101 --bases EX01,EX02 --hub http://127.0.0.1:18080
                   --station https://127.0.0.1:18443 --ca ca.pem --jeton-station FICHIER
                   --jeton-admin FICHIER --sortie releve.tsv
  sonde.py analyse releve.tsv --debut T0 --fin T1 [--rover 1]

« releve » tourne jusqu'à SIGTERM. Une ligne par seconde :
  t  octets_rover_1  octets_rover_2  health  db  caster  station  admin
- rover : client NTRIP ordinaire, rebranché seul toutes les 2 s quand il est coupé, et après
  10 s sans octet (comme un rover) ;
- health : code HTTP de /health (0 = pas de réponse), db et caster : 1, 0 ou - ;
- station : code HTTP de l'API des Stations (HTTPS, jeton, autorité épinglée), 0 = pas de réponse
  ou certificat refusé ; relevé toutes les 3 s (limite de 30 appels par minute et par jeton) ;
- admin : code HTTP d'une lecture du back-office avec un jeton d'administrateur.

« analyse » sort des lignes « clé<TAB>valeur » : plus longue coupure de chaque regard à partir
du début de la panne, délai du premier signe, délai de retour après la fin de la panne.
Bibliothèque standard seulement. Essais sur la boucle locale seulement.
"""
import argparse
import json
import socket
import ssl
import sys
import threading
import time
import urllib.error
import urllib.request


class Rover(threading.Thread):
    """Client NTRIP 1.0 minimal : compte les octets de correction reçus."""

    def __init__(self, hote, port, base):
        super().__init__(daemon=True)
        self.hote, self.port, self.base = hote, port, base
        self.octets = 0
        self.verrou = threading.Lock()

    def prendre(self):
        with self.verrou:
            n, self.octets = self.octets, 0
        return n

    def run(self):
        while True:
            try:
                with socket.create_connection((self.hote, self.port), timeout=3) as s:
                    s.settimeout(10)
                    s.sendall(
                        f"GET /{self.base} HTTP/1.0\r\nUser-Agent: NTRIP SondePannes/1.0\r\n\r\n".encode()
                    )
                    tete = s.recv(4096)
                    # Base absente : le caster répond « SOURCETABLE 200 OK » et envoie sa table.
                    # Ce ne sont pas des corrections : seul « ICY 200 OK » (ou HTTP 200 hors
                    # table) ouvre un flux.
                    premiere = tete.split(b"\r\n", 1)[0]
                    if b"200" not in premiere or b"SOURCETABLE" in premiere or b"gnss/sourcetable" in tete[:512]:
                        raise OSError("refus du caster ou base absente")
                    reste = tete.split(b"\r\n\r\n", 1)
                    reste = reste[1] if len(reste) == 2 else tete.split(b"\r\n", 1)[-1]
                    with self.verrou:
                        self.octets += len(reste)
                    while True:
                        d = s.recv(65536)
                        if not d:
                            break
                        with self.verrou:
                            self.octets += len(d)
            except OSError:
                pass
            time.sleep(2)


def http(url, jeton=None, contexte=None):
    """Code HTTP et corps (0 et b'' si aucune réponse)."""
    req = urllib.request.Request(url)
    if jeton:
        req.add_header("authorization", "Bearer " + jeton)
    try:
        with urllib.request.urlopen(req, timeout=2, context=contexte) as r:
            return r.status, r.read(65536)
    except urllib.error.HTTPError as e:
        return e.code, b""
    except (OSError, ValueError):
        return 0, b""


def releve(a):
    hote, port = a.caster.rsplit(":", 1)
    rovers = [Rover(hote, int(port), b) for b in a.bases.split(",")][:2]
    for r in rovers:
        r.start()
    ctx = ssl.create_default_context(cafile=a.ca)
    lire = lambda f: open(f, encoding="ascii").read().strip()
    with open(a.sortie, "a", encoding="ascii", buffering=1) as f:
        prochain = time.time()
        tour, st = 0, 0
        while True:
            prochain += 1
            time.sleep(max(0, prochain - time.time()))
            code, corps = http(a.hub + "/health")
            db = caster = "-"
            if corps:
                try:
                    d = json.loads(corps)
                    db, caster = int(bool(d.get("db"))), int(bool(d.get("caster")))
                except ValueError:
                    pass
            # L'API des Stations limite à 30 appels par minute et par jeton : un appel toutes les
            # 3 s, la dernière réponse vaut pour les secondes entre deux appels.
            if tour % 3 == 0:
                st, _ = http(a.station + "/api/v1/station/events", lire(a.jeton_station), ctx)
            tour += 1
            ad, _ = http(a.hub + "/api/v1/bases", lire(a.jeton_admin))
            o = [r.prendre() for r in rovers] + [0]
            f.write(f"{time.time():.1f}\t{o[0]}\t{o[1]}\t{code}\t{db}\t{caster}\t{st}\t{ad}\n")


def plus_longue(lignes, debut, mauvais):
    """Plus longue suite de secondes « mauvaises » commencée à partir de debut (durée en s)."""
    pire, depuis = 0.0, None
    for l in lignes:
        if l["t"] < debut:
            continue
        if mauvais(l):
            depuis = l["t"] if depuis is None else depuis
            pire = max(pire, l["t"] - depuis + 1)
        else:
            depuis = None
    return pire


def analyse(a):
    lignes = []
    for brut in open(a.fichier, encoding="ascii"):
        c = brut.split("\t")
        if len(c) != 8:
            continue
        lignes.append(
            dict(t=float(c[0]), r1=int(c[1]), r2=int(c[2]), health=int(c[3]), db=c[4], caster=c[5],
                 station=int(c[6]), admin=int(c[7]))
        )
    mauvais = {
        "rover1": lambda l: l["r1"] == 0,
        "rover2": lambda l: l["r2"] == 0,
        "health": lambda l: l["health"] != 200 or l["db"] != "1" or l["caster"] != "1",
        "station": lambda l: l["station"] != 200,
        "admin": lambda l: l["admin"] != 200,
    }
    avant = [l for l in lignes if l["t"] < a.debut]
    print(f"secondes_relevees\t{len(lignes)}")
    for nom, m in mauvais.items():
        # Régime normal avant la panne : part des secondes mauvaises (doit être 0).
        print(f"{nom}_mauvais_avant\t{sum(1 for l in avant if m(l))}/{len(avant)}")
        print(f"{nom}_coupure_max_s\t{plus_longue(lignes, a.debut, m):.0f}")
        premier = next((l["t"] for l in lignes if l["t"] >= a.debut and m(l)), None)
        print(f"{nom}_premier_signe_s\t{'-' if premier is None else f'{premier - a.debut:.0f}'}")
    # Retour : première seconde après la fin de la panne à partir de laquelle les regards choisis
    # restent bons 10 s de suite.
    regards = [n for n in mauvais if n != "rover2"] if a.rover == 1 else list(mauvais)
    apres = [l for l in lignes if l["t"] >= a.fin]
    retour = None
    for i, l in enumerate(apres):
        suite = apres[i:i + 10]
        if len(suite) == 10 and not any(mauvais[n](x) for n in regards for x in suite):
            retour = l["t"] - a.fin
            break
    print(f"retour_s\t{'jamais' if retour is None else f'{retour:.0f}'}")
    for nom in regards:
        m = mauvais[nom]
        r = None
        for i, l in enumerate(apres):
            suite = apres[i:i + 10]
            if len(suite) == 10 and not any(m(x) for x in suite):
                r = l["t"] - a.fin
                break
        print(f"{nom}_retour_s\t{'jamais' if r is None else f'{r:.0f}'}")


def main():
    p = argparse.ArgumentParser()
    s = p.add_subparsers(dest="cmd", required=True)
    r = s.add_parser("releve")
    for o in ("caster", "bases", "hub", "station", "ca", "jeton-station", "jeton-admin", "sortie"):
        r.add_argument("--" + o, required=True)
    an = s.add_parser("analyse")
    an.add_argument("fichier")
    an.add_argument("--debut", type=float, required=True)
    an.add_argument("--fin", type=float, required=True)
    an.add_argument("--rover", type=int, default=2, help="1 : le rover témoin (2) ne compte pas pour le retour")
    a = p.parse_args()
    for adresse in (getattr(a, "caster", ""), getattr(a, "hub", ""), getattr(a, "station", "")):
        if adresse and "127.0.0.1" not in adresse:
            sys.exit("essais sur 127.0.0.1 seulement")
    (releve if a.cmd == "releve" else analyse)(a)


if __name__ == "__main__":
    main()
