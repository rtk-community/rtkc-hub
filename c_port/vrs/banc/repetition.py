#!/usr/bin/env python3
"""Banc temps réel de `gnss-vrs repetition` (rejeu, reseau, mobile), sur 127.0.0.1 seulement.

Un faux caster NTRIP (ce fichier) relaie les bases publiées par `rejeu` (SOURCE) vers leurs
abonnés (`reseau`, la voie « proche » de `mobile`), et la voie « vrs » du rover (`GET /VBS`
avec GGA) vers le service (`reseau --ecoute`), comme le caster du hub le fait avec vbsd. Les
trois rôles tournent d'abord avec l'exécutable Rust (gnss-vrs-ref), puis avec l'exécutable C,
sur le réseau simulé de gv-jeux, avec une horloge accélérée (`--vitesse`, `--depart-mur`,
`--decalage`) partie quelques secondes après le lancement.

Comparé octet pour octet entre Rust et C :
- les octets publiés par `rejeu` pour chaque base (RTCM 1005, 1033, 1019/1046, MSM7) ;
- les octets de la station virtuelle servie par `reseau` au rover, connexion par connexion, à UN
  écart voulu près (décision du propriétaire, 16/12/2026) : la 1033 jointe. Le Rust y annonce
  l'antenne réelle de la base d'ancrage ; le C annonce `ADVNULLANTENNA  NONE` (les observations sont
  neutralisées de cette antenne, la lui laisser annoncer ferait réappliquer la correction au rover).
  Toutes les autres trames se comparent octet pour octet, dans le même ordre ; les 1033 se comparent
  champ par champ (voir `comparer_station_virtuelle`) ;
- les journaux du service (hors colonnes mesurées : attente, calcul, délai, rovers connectés,
  servis, refusés), du témoin, des alertes, et la liste des bases mises de côté ;
- le journal du rover (hors délai mesuré) et son bilan (hors délais) ;
- la sortie standard, et la sortie d'erreur triée (l'ordre entre bases et rôles dépend des
  fils et des processus), les numéros de port mis à part.

Ce qui reste non déterministe et comment c'est neutralisé :
- la connexion du rover au service : le caster ne la fait qu'une fois une époque servie à la
  sonde du service (il lit son journal) ; avant, il répond déjà « ICY 200 OK » au rover et garde
  ses GGA ; ainsi la première époque servie et l'encodeur MSM7 du rover sont les mêmes ;
- une coupure de base (`--coupures`) n'est pas jouée : au retour, sa première époque arrive en
  course avec celles des autres bases (le lot part sans elle, ou non) ; c'est vrai du Rust contre
  lui-même (un fil par base) ;
- les temps mesurés (colonnes et champs listés ci-dessus) ;
- la ligne du témoin de la dernière époque (voir plus bas) ;
- l'état du moteur (`--etat-service`) est écrit à une cadence en secondes du PC, avec des
  identifiants de session tirés au hasard : seuls sa validité JSON et son schéma sont vérifiés.

    repetition.py REF C JEUX [PREFIXE_C...]
"""

import calendar
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time

REF, CBIN, JEUX = (os.path.abspath(a) for a in sys.argv[1:4])
PREFIXE = sys.argv[4:]
SIM = os.path.join(JEUX, "simule")
BASES = ["V1", "V2", "V3", "V4", "V6", "V7", "V8", "V9"]
TEMOIN = "V5"
VITESSE = 10.0
DEBUT_H = 10.0          # fenêtre rejouée (heure GPS du jour simulé)
HEURES = 0.5
PORTE_SOD = 36000 + 150  # le caster relie le rover au service après la première époque servie (sonde)
MOBILE_DEBUT_H = 36900 / 3600.0


def port_libre():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def gps_vers_unix(y, mo, d, h, mi, s):
    return calendar.timegm((y, mo, d, h, mi, s)) - 18


class Caster:
    """Faux caster NTRIP 1 : SOURCE, GET de base, GET /VBS relayé vers le service."""

    def __init__(self, service, journal, dossier):
        self.service = service
        self.journal = journal
        self.dossier = dossier
        self.verrou = threading.Lock()
        self.abonnes = {}
        self.publie = {}
        self.vbs = []
        self.prise = socket.socket()
        self.prise.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.prise.bind(("127.0.0.1", 0))
        self.prise.listen(64)
        self.port = self.prise.getsockname()[1]
        self.fini = False
        threading.Thread(target=self.accepter, daemon=True).start()

    def accepter(self):
        while not self.fini:
            try:
                c, _ = self.prise.accept()
            except OSError:
                return
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        buf = b""
        while b"\r\n\r\n" not in buf:
            d = c.recv(4096)
            if not d:
                c.close()
                return
            buf += d
        tete, reste = buf.split(b"\r\n\r\n", 1)
        ligne = tete.split(b"\r\n")[0].decode("latin-1")
        m = re.match(r"SOURCE (\S*) /(\S+)", ligne)
        if m:
            self.source(c, m.group(2))
            return
        m = re.match(r"GET /(\S*) HTTP", ligne)
        if not m:
            c.close()
            return
        mp = m.group(1)
        if mp == "VBS":
            self.rover(c, reste)
            return
        c.sendall(b"ICY 200 OK\r\n\r\n")
        with self.verrou:
            self.abonnes.setdefault(mp, []).append(c)
        try:
            while c.recv(4096):
                pass
        except OSError:
            pass
        with self.verrou:
            if c in self.abonnes.get(mp, []):
                self.abonnes[mp].remove(c)
        c.close()

    def source(self, c, mp):
        c.sendall(b"ICY 200 OK\r\n\r\n")
        while True:
            try:
                d = c.recv(65536)
            except OSError:
                d = b""
            if not d:
                break
            with self.verrou:
                self.publie[mp] = self.publie.get(mp, b"") + d
                for a in list(self.abonnes.get(mp, [])):
                    try:
                        a.sendall(d)
                    except OSError:
                        self.abonnes[mp].remove(a)
        c.close()

    def porte_ouverte(self):
        try:
            with open(self.journal) as f:
                for l in f:
                    s = l.split(",")[0]
                    c = l.split(",")
                    if s.isdigit() and int(s) >= PORTE_SOD and len(c) > 11 and c[11] == "SERT":
                        return True
        except OSError:
            pass
        return False

    def rover(self, c, reste):
        c.sendall(b"ICY 200 OK\r\n\r\n")
        gga = [reste]
        etat = {"fin": False}

        def lire_rover():
            while True:
                try:
                    d = c.recv(4096)
                except OSError:
                    d = b""
                if not d:
                    etat["fin"] = True
                    return
                gga.append(d)

        threading.Thread(target=lire_rover, daemon=True).start()
        while not etat["fin"] and not self.porte_ouverte():
            time.sleep(0.01)
        texte = b"".join(gga).decode("latin-1")
        m = re.search(r"\$G.GGA,[^,]*,(\d\d)(\d\d\.\d+),([NS]),(\d\d\d)(\d\d\.\d+),([EW]),\d+,\d+,[^,]*,([-\d.]+)", texte)
        lat = (int(m.group(1)) + float(m.group(2)) / 60) * (1 if m.group(3) == "N" else -1)
        lon = (int(m.group(4)) + float(m.group(5)) / 60) * (1 if m.group(6) == "E" else -1)
        alt = float(m.group(7))
        envoye = len(gga)
        while not etat["fin"]:
            s = socket.create_connection(("127.0.0.1", self.service))
            s.sendall(f"GET /{lat:.6f}/{lon:.6f}/{alt:.1f} HTTP/1.0\r\nUser-Agent: NTRIP banc\r\n\r\n".encode())
            rep = b""
            while b"\r\n\r\n" not in rep:
                d = s.recv(4096)
                if not d:
                    break
                rep += d
            tete, _, corps = rep.partition(b"\r\n\r\n")
            if b" 200" not in tete.split(b"\r\n")[0]:
                s.close()
                time.sleep(1.0)
                continue
            octets = bytearray(corps)
            self.vbs.append(octets)
            s.settimeout(0.05)
            while not etat["fin"]:
                while envoye < len(gga):
                    try:
                        s.sendall(gga[envoye])
                    except OSError:
                        pass
                    envoye += 1
                try:
                    d = s.recv(65536)
                except socket.timeout:
                    continue
                except OSError:
                    d = b""
                if not d:
                    break
                octets += d
                try:
                    c.sendall(d)
                except OSError:
                    etat["fin"] = True
            s.close()
            time.sleep(1.0)
        c.close()

    def arreter(self):
        self.fini = True
        self.prise.close()
        for mp, o in self.publie.items():
            with open(os.path.join(self.dossier, f"publie-{mp}.bin"), "wb") as f:
                f.write(o)
        for i, o in enumerate(self.vbs):
            with open(os.path.join(self.dossier, f"vbs-{i}.bin"), "wb") as f:
                f.write(bytes(o))


def passage(cmd, dossier, prefixe):
    os.makedirs(dossier, exist_ok=True)
    service = port_libre()
    caster = Caster(service, os.path.join(dossier, "reseau.csv"), dossier)
    depart = time.time() + 4.0
    debut_sim = gps_vers_unix(2026, 11, 2, 9, 0, 0) + DEBUT_H * 3600 - 9 * 3600 - 20.0
    horloge = ["--vitesse", str(VITESSE), "--depart-mur", f"{depart:.3f}", "--decalage", f"{depart - debut_sim:.3f}"]
    c = f"127.0.0.1:{caster.port}"
    sorties = {}

    def lancer(nom, args):
        o = open(os.path.join(dossier, f"{nom}.out"), "wb")
        e = open(os.path.join(dossier, f"{nom}.err"), "wb")
        sorties[nom] = (o, e)
        return subprocess.Popen(prefixe + [cmd, "repetition"] + args, stdout=o, stderr=e, cwd=dossier)

    reseau = lancer("reseau", ["reseau", "--caster", c, "--bases", ",".join(BASES), "--atx",
                               os.path.join(JEUX, "igs20.atx"), "--ecoute", f"127.0.0.1:{service}",
                               "--journal", "reseau.csv", "--temoin", TEMOIN, "--journal-temoin", "temoin.csv",
                               "--alertes", "alertes.csv", "--bases-ecartees", "ecartees.txt",
                               "--etat-service", "etat.json", "--etat-cadence-s", "2", "--attente-s", "8",
                               "--sonde", "44.2,4.6,150", "--bases-stable-s", "300", "--bases-calme-s", "300",
                               "--role", "reseau"] + horloge)
    time.sleep(1.0)
    mobile = lancer("mobile", ["mobile", "--simule", SIM, "--cible", TEMOIN, "--caster", c, "--proche", "V4",
                               "--journal", "mobile.csv", "--bilan", "bilan.json", "--debut-h", f"{MOBILE_DEBUT_H:.6f}",
                               "--heures", f"{DEBUT_H + HEURES - MOBILE_DEBUT_H:.6f}", "--attente-s", "10",
                               "--role", "mobile"] + horloge)
    time.sleep(1.0)
    mdp = ",".join(f"{b}=x" for b in BASES + [TEMOIN])
    rejeu = lancer("rejeu", ["rejeu", "--simule", SIM, "--caster", c, "--mdp", mdp, "--debut-h", str(DEBUT_H),
                             "--heures", str(HEURES), "--silences", "V3:500:20",
                             "--deplacer", "V7:700:0.4", "--declarer", "V8:800:0.15", "--role", "rejeu"] + horloge)
    codes = {"rejeu": rejeu.wait(timeout=600), "mobile": mobile.wait(timeout=600)}
    time.sleep(2.0)
    reseau.send_signal(signal.SIGTERM)
    reseau.wait(timeout=60)
    codes["reseau"] = "signal"
    caster.arreter()
    for o, e in sorties.values():
        o.close()
        e.close()
    with open(os.path.join(dossier, "codes"), "w") as f:
        f.write(json.dumps(codes, sort_keys=True) + "\n")
    return caster.port, service


def colonnes(chemin, sauf):
    try:
        lignes = open(chemin, encoding="utf-8", errors="replace").read().splitlines()
    except OSError:
        return None
    return [",".join(x for i, x in enumerate(l.split(",")) if i not in sauf) for l in lignes]


def normaliser_err(chemin, ports):
    t = open(chemin, encoding="utf-8", errors="replace").read()
    for p in ports:
        t = t.replace(str(p), "PORT")
    return sorted(t.splitlines())


def bilan_sans_delais(chemin):
    try:
        b = json.load(open(chemin))
    except (OSError, ValueError):
        return None
    for v in b["voies"].values():
        for k in ("delai_median_s", "delai_p95_s", "delai_max_s"):
            v.pop(k, None)
    return b


def crc24q(b):
    c = 0
    for x in b:
        c ^= x << 16
        for _ in range(8):
            c <<= 1
            if c & 0x1000000:
                c ^= 0x1864CFB
    return c & 0xFFFFFF


def trames_rtcm(b):
    """Découpe un flux RTCM en trames (octets entiers) ; None si une trame est tronquée ou de CRC faux."""
    i, out = 0, []
    while i < len(b):
        if b[i] != 0xD3 or i + 3 > len(b):
            return None
        n = ((b[i + 1] & 3) << 8) | b[i + 2]
        t = b[i:i + 6 + n]
        if len(t) != 6 + n or crc24q(t[:-3]) != int.from_bytes(t[-3:], "big"):
            return None
        out.append(t)
        i += 6 + n
    return out


def champs_1033(t):
    """(station, antenne, réglage, série d'antenne, récepteur, micrologiciel, série du récepteur) d'une trame 1033."""
    p = t[3:-3]
    bits = int.from_bytes(p, "big")
    nb = len(p) * 8
    pos = 12

    def lire(n):
        nonlocal pos
        v = (bits >> (nb - pos - n)) & ((1 << n) - 1)
        pos += n
        return v

    def chaine():
        return bytes(lire(8) for _ in range(lire(8)))

    station = (lire(12))
    antenne = chaine()
    reglage = lire(8)
    return station, antenne, reglage, chaine(), chaine(), chaine(), chaine()


def comparer_station_virtuelle(a, b):
    """Station virtuelle servie : Rust contre C, à l'écart voulu de la 1033 près. Rend la liste des écarts."""
    ta, tb = trames_rtcm(a), trames_rtcm(b)
    if ta is None or tb is None:
        return ["flux RTCM illisible (trame tronquée ou CRC faux)"]
    type_de = lambda t: (t[3] << 4) | (t[4] >> 4)
    mal = []
    if [type_de(t) for t in ta] != [type_de(t) for t in tb]:
        return ["suite des types de messages différente"]
    nul = b"ADVNULLANTENNA  NONE"
    n_1033 = 0
    for k, (x, y) in enumerate(zip(ta, tb)):
        if type_de(x) != 1033:
            if x != y:
                mal.append(f"trame {k} (type {type_de(x)}) différente")
            continue
        n_1033 += 1
        sa, aa, ra, na, rca, fa, za = champs_1033(x)
        sb, ab, rb, nb_, rcb, fb, zb = champs_1033(y)
        if not aa or aa == nul:
            mal.append(f"trame {k} : le Rust devait annoncer l'antenne réelle de l'ancre ({aa!r})")
        if (ab, rb, nb_) != (nul, 0, b""):
            mal.append(f"trame {k} : le C devait annoncer ADVNULLANTENNA, réglage 0, sans série ({ab!r}, {rb}, {nb_!r})")
        if (sa, rca, fa, za) != (sb, rcb, fb, zb):
            mal.append(f"trame {k} : station, récepteur, micrologiciel ou série du récepteur différents")
    if n_1033 == 0:
        mal.append("aucune 1033 dans la station virtuelle (l'écart voulu n'est plus observé)")
    return mal


def schema(x):
    if isinstance(x, dict):
        return {k: schema(v) for k, v in x.items() if k not in ("rovers", "tuiles", "temoins")}
    if isinstance(x, list):
        return [schema(x[0])] if x else []
    return type(x).__name__


def main():
    travail = tempfile.mkdtemp(prefix="rep-banc-", dir="/tmp/essai-0" if os.path.isdir("/tmp/essai-0") else None)
    ports = {}
    for nom, cmd, pre in (("ref", REF, []), ("c", CBIN, PREFIXE)):
        ports[nom] = passage(cmd, os.path.join(travail, nom), pre)
    r, c = os.path.join(travail, "ref"), os.path.join(travail, "c")
    ecarts = 0
    n = 0

    def comparer(nom, a, b):
        nonlocal ecarts, n
        n += 1
        if a != b:
            ecarts += 1
            print(f"ÉCART {nom}")
            if isinstance(a, list) and isinstance(b, list):
                for i, (x, y) in enumerate(zip(a, b)):
                    if x != y:
                        print(f"  ligne {i}: {x!r}\n          {y!r}")
                        break
                print(f"  {len(a)} lignes contre {len(b)}")

    lire = lambda d, f: open(os.path.join(d, f), "rb").read() if os.path.exists(os.path.join(d, f)) else None
    for mp in BASES + [TEMOIN]:
        a, b = lire(r, f"publie-{mp}.bin"), lire(c, f"publie-{mp}.bin")
        comparer(f"octets publiés {mp} ({len(a or b'')} octets)", a, b)
    vr = sorted(f for f in os.listdir(r) if f.startswith("vbs-"))
    vc = sorted(f for f in os.listdir(c) if f.startswith("vbs-"))
    comparer("connexions du rover au service", vr, vc)
    for f in vr:
        comparer(f"station virtuelle servie, {f} ({len(lire(r, f) or b"")} octets, 1033 à l'écart voulu près)",
                 comparer_station_virtuelle(lire(r, f) or b"", lire(c, f) or b""), [])
    comparer("journal du service", colonnes(os.path.join(r, "reseau.csv"), {2, 3, 4, 8, 9, 10}),
             colonnes(os.path.join(c, "reseau.csv"), {2, 3, 4, 8, 9, 10}))
    # Témoin : la dernière époque de la fenêtre n'est jugée que si sa mesure arrive avant le lot
    # (course entre le flux du témoin et celui des bases, déjà dans le Rust) ; elle est écartée.
    dernier = int((DEBUT_H + HEURES) * 3600) - 10
    garde = lambda d: [l for l in (colonnes(os.path.join(d, "temoin.csv"), set()) or [])
                       if not (l.split(",")[0].isdigit() and int(l.split(",")[0]) >= dernier)]
    comparer("temoin.csv (sans la dernière époque)", garde(r), garde(c))
    for f in ("alertes.csv", "ecartees.txt", "codes"):
        comparer(f, lire(r, f), lire(c, f))
    comparer("journal du rover", colonnes(os.path.join(r, "mobile.csv"), {3}), colonnes(os.path.join(c, "mobile.csv"), {3}))
    comparer("bilan du rover", bilan_sans_delais(os.path.join(r, "bilan.json")),
             bilan_sans_delais(os.path.join(c, "bilan.json")))
    for role in ("rejeu", "reseau"):
        comparer(f"sortie standard {role}", lire(r, f"{role}.out"), lire(c, f"{role}.out"))
    comparer("sortie standard mobile (hors délais)",
             bilan_sans_delais(os.path.join(r, "mobile.out")), bilan_sans_delais(os.path.join(c, "mobile.out")))
    for role in ("rejeu", "reseau", "mobile"):
        comparer(f"sortie d'erreur {role} (triée)", normaliser_err(os.path.join(r, f"{role}.err"), ports["ref"]),
                 normaliser_err(os.path.join(c, f"{role}.err"), ports["c"]))
    try:
        er, ec = json.load(open(os.path.join(r, "etat.json"))), json.load(open(os.path.join(c, "etat.json")))
        comparer("état du moteur : schéma", schema(er), schema(ec))
    except (OSError, ValueError) as e:
        comparer(f"état du moteur lisible ({e})", 0, 1)
    nl = len(colonnes(os.path.join(r, "mobile.csv"), set()) or [])
    print(f"banc temps réel : {n} comparaisons, {ecarts} écarts ; rover : {nl} lignes ; dossier {travail}")
    sys.exit(1 if ecarts else 0)


main()
