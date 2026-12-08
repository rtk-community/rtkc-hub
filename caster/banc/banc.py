#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Banc de comparaison de deux casters NTRIP, indépendant de leur implémentation.

Le banc ne connaît des casters que leur ligne de commande, leurs fichiers de configuration et
le réseau (127.0.0.1). Il lance chaque caster à son tour sur les mêmes ports, lui fait jouer les
mêmes scénarios (fichiers de banc/scenarios/), enregistre tout ce qu'il reçoit (réponses, flux,
fermetures, code de sortie) et les journaux utiles, normalise ce qui dépend de l'heure ou du
noyau (banc/normalisation.txt), puis compare les deux transcriptions octet pour octet.

    banc.py --a BIN_A [--config-a DIR] --b BIN_B [--config-b DIR] [options]
    banc.py --a BIN_A [--config-a DIR] --enregistrer DIR      # transcriptions de référence
    banc.py --b BIN_B [--config-b DIR] --oracle DIR            # comparaison à ces références

Voir banc/README.md. Bibliothèque standard Python seulement.

Copié du dépôt principal (c_port/caster/banc/, code du projet) dans le dépôt du caster C23 ;
ajouts : --commande-a et --commande-b, pour deux casters qui ne se lancent pas pareil ; la
commande `msm` (messages MSM réalistes, pour les filtres RTCM : banc 12).
"""
import argparse
import base64
import difflib
import hashlib
import os
import pathlib
import re
import select
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import time

ICI = pathlib.Path(__file__).resolve().parent


# ---------------------------------------------------------------------------------------------
# Outils

def octets(texte):
    """Chaîne du scénario -> octets : échappements Python (\\r, \\n, \\xNN), latin-1."""
    return texte.encode("latin-1").decode("unicode_escape").encode("latin-1")


def echapper(data):
    """Octets -> texte lisible et sans perte (une ligne de transcription par ligne reçue)."""
    out = []
    for b in data:
        c = chr(b)
        if c == "\\":
            out.append("\\\\")
        elif c == "\r":
            out.append("\\r")
        elif c == "\n":
            out.append("\\n\n")
        elif c == "\t":
            out.append("\\t")
        elif 32 <= b < 127:
            out.append(c)
        else:
            out.append("\\x%02x" % b)
    return "".join(out)


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame_rtcm(msg_type, longueur, graine):
    """Trame RTCM 3 valide : type sur 12 bits, charge déterministe, CRC24Q."""
    longueur = max(2, longueur)
    charge = bytearray(longueur)
    charge[0] = (msg_type >> 4) & 0xFF
    charge[1] = ((msg_type & 0xF) << 4) | (graine & 0xF)
    for i in range(2, longueur):
        charge[i] = (graine * 31 + i * 7) & 0xFF
    trame = bytes([0xD3, (longueur >> 8) & 0x03, longueur & 0xFF]) + bytes(charge)
    c = crc24q(trame)
    return trame + bytes([(c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF])


def trame_1005(lat, lon, alt=100.0, station=0):
    """Trame RTCM 1005 (position ECEF de la base), pour le choix de la base la plus proche."""
    import math
    a = 6378137.0
    f = 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    x = (n + alt) * math.cos(la) * math.cos(lo)
    y = (n + alt) * math.cos(la) * math.sin(lo)
    z = (n * (1 - e2) + alt) * math.sin(la)
    bits = []

    def put(v, nb):
        v &= (1 << nb) - 1
        for i in range(nb - 1, -1, -1):
            bits.append((v >> i) & 1)
    put(1005, 12); put(station, 12); put(0, 6); put(1, 1); put(0, 1); put(0, 1); put(0, 1)
    put(round(x * 10000), 38); put(0, 1); put(0, 1)
    put(round(y * 10000), 38); put(0, 2)
    put(round(z * 10000), 38)
    while len(bits) % 8:
        bits.append(0)
    charge = bytes(int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8))
    trame = bytes([0xD3, (len(charge) >> 8) & 0x03, len(charge) & 0xFF]) + charge
    c = crc24q(trame)
    return trame + bytes([(c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF])


class Hasard:
    """Suite pseudo-aléatoire fixe (splitmix64), la même sur toute version de Python."""

    def __init__(self, graine):
        self.x = graine & 0xFFFFFFFFFFFFFFFF

    def suivant(self):
        self.x = (self.x + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
        z = self.x
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        return z ^ (z >> 31)

    def entre(self, a, b):
        """Entier de a à b compris."""
        return a + self.suivant() % (b - a + 1)


def trame_msm(msg_type, graine, nsat=8, signaux=(2, 16), cellules=None, octets_en_moins=0):
    """Trame MSM 1 à 7 (RTCM 10403.3 § 3.5.6) aux valeurs plausibles et fixées par la graine :
    satellites tirés parmi 1-36, toutes les cellules présentes (sauf `cellules` : un sur deux),
    distances grossières de 64 à 90 ms, C/N0 de 20 à 55 dBHz. `octets_en_moins` retire des octets
    à la fin du message (CRC recalculé) : message trop court pour ses champs."""
    h = Hasard(graine * 7919 + msg_type)
    sats = []
    while len(sats) < nsat:
        s = h.entre(1, 36 if nsat <= 36 else 64)
        if s not in sats:
            sats.append(s)
    sats.sort()
    signaux = sorted(signaux)
    masque = [1 if cellules is None or (k % 2 == 0) else 0 for k in range(nsat * len(signaux))]
    ncel = sum(masque)
    sous = msg_type % 10
    bits = []

    def put(v, nb):
        v &= (1 << nb) - 1
        for i in range(nb - 1, -1, -1):
            bits.append((v >> i) & 1)
    put(msg_type, 12); put(h.entre(0, 4095), 12); put(h.entre(0, (1 << 30) - 1), 30)
    put(0, 1); put(h.entre(0, 7), 3); put(0, 7); put(1, 2); put(0, 2); put(0, 1); put(0, 3)
    for i in range(1, 65):
        put(1 if i in sats else 0, 1)
    for i in range(1, 33):
        put(1 if i in signaux else 0, 1)
    for c in masque:
        put(c, 1)
    rint = [h.entre(64, 90) for _ in sats]
    if sous in (4, 5, 6, 7):
        for v in rint:
            put(v, 8)
    if sous in (5, 7):
        for _ in sats:
            put(h.entre(0, 15), 4)
    for _ in sats:
        put(h.entre(0, 1023), 10)
    if sous in (5, 7):
        for _ in sats:
            put(h.entre(-800, 800), 14)
    fin = sous >= 6
    champs = {1: ["pr"], 2: ["cp", "lock", "half"], 3: ["pr", "cp", "lock", "half"]}.get(
        sous, ["pr", "cp", "lock", "half", "cnr"] + (["prr"] if sous in (5, 7) else []))
    tailles = {"pr": 20 if fin else 15, "cp": 24 if fin else 22, "lock": 10 if fin else 4, "half": 1,
               "cnr": 10 if fin else 6, "prr": 15}
    for nom in champs:
        nb = tailles[nom]
        for _ in range(ncel):
            if nom == "cnr":
                v = h.entre(20 * 16, 55 * 16) if fin else h.entre(20, 55)
            elif nom == "lock":
                v = h.entre(0, (1 << nb) - 1)
            elif nom == "half":
                v = 1 if h.entre(0, 9) == 0 else 0
            else:
                v = h.entre(-(1 << (nb - 2)), 1 << (nb - 2))
            put(v, nb)
    while len(bits) % 8:
        bits.append(0)
    charge = bytes(int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8))
    if octets_en_moins:
        charge = charge[:-octets_en_moins]
    trame = bytes([0xD3, (len(charge) >> 8) & 0x03, len(charge) & 0xFF]) + charge
    c = crc24q(trame)
    return trame + bytes([(c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF])


def nmea_gga(lat, lon, alt=100.0, qualite=1, sats=12, hdop=0.9, heure="120000.00"):
    def dm(v, deg_digits):
        h = abs(v)
        d = int(h)
        m = (h - d) * 60
        return "%0*d%010.7f" % (deg_digits, d, m)
    corps = "GPGGA,%s,%s,%s,%s,%s,%d,%02d,%.2f,%.3f,M,47.000,M,," % (
        heure, dm(lat, 2), "N" if lat >= 0 else "S", dm(lon, 3), "E" if lon >= 0 else "W",
        qualite, sats, hdop, alt)
    ck = 0
    for ch in corps:
        ck ^= ord(ch)
    return ("$%s*%02X\r\n" % (corps, ck)).encode("ascii")


# ---------------------------------------------------------------------------------------------
# Exécution d'un scénario sur un caster

class Echec(Exception):
    pass


class Caster:
    def __init__(self, commande, travail, ports):
        self.commande = commande
        self.travail = travail
        self.ports = ports
        self.proc = None
        self.code = None

    def demarrer(self, attente=10.0):
        # Ports du banc libres avant le lancement : sinon on parlerait à un autre processus.
        for nom, port in self.ports.items():
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                    raise SystemExit("banc : port %d (%s) déjà occupé ; arrêter l'autre processus" % (port, nom))
            except OSError:
                pass
        self.sortie = open(self.travail / "sortie.txt", "wb")
        self.proc = subprocess.Popen(self.commande, cwd=self.travail, stdout=self.sortie,
                                     stderr=subprocess.STDOUT, start_new_session=True)
        fin = time.monotonic() + attente
        while time.monotonic() < fin:
            if self.proc.poll() is not None:
                return False
            try:
                with socket.create_connection(("127.0.0.1", self.ports["main"]), timeout=0.2):
                    pass
                # Laisse le caster traiter (et journaliser) cette connexion de sonde avant le
                # scénario : sinon sa fermeture se mêle aux premières lignes du journal.
                time.sleep(0.5)
                return True
            except OSError:
                time.sleep(0.05)
        return False

    def signal(self, nom):
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(getattr(signal, "SIG" + nom))

    def attendre_fin(self, delai):
        try:
            self.code = self.proc.wait(delai)
        except subprocess.TimeoutExpired:
            self.code = None
        return self.code

    def arreter(self):
        if self.proc is None:
            return None
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(15)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.code = self.proc.returncode
        self.sortie.close()
        return self.code


class Connexion:
    def __init__(self):
        self.sock = None
        self.tampon = b""
        self.eof = False


class Joueur:
    def __init__(self, caster, travail, gabarits, ports, valeurs, regles):
        self.regles = regles
        self.caster = caster
        self.travail = travail
        self.gabarits = gabarits
        self.ports = ports
        self.valeurs = valeurs
        self.cnx = {}
        self.ecoutes = {}
        self.lignes = []
        self.recus = 0

    def note(self, texte):
        self.lignes.append(texte)

    # -- réception ------------------------------------------------------------------------
    def _lire(self, c, fin):
        """Lit ce qui arrive jusqu'à l'échéance ; rend False si rien n'est arrivé."""
        reste = fin - time.monotonic()
        if reste <= 0 or c.eof:
            return False
        r, _, _ = select.select([c.sock], [], [], reste)
        if not r:
            return False
        try:
            data = c.sock.recv(65536)
        except ConnectionResetError:
            data = b""
            c.reset = True
        if not data:
            c.eof = True
            return False
        c.tampon += data
        self.recus += len(data)
        return True

    def recv(self, nom, mode, valeur, delai, empreinte):
        c = self.cnx[nom]
        fin = time.monotonic() + delai
        etat = ""
        if mode == "until":
            motif = octets(valeur)
            while motif not in c.tampon and not c.eof and time.monotonic() < fin:
                self._lire(c, fin)
            i = c.tampon.find(motif)
            if i >= 0:
                data, c.tampon = c.tampon[:i + len(motif)], c.tampon[i + len(motif):]
            else:
                data, c.tampon = c.tampon, b""
                etat = " [EOF]" if c.eof else " [DÉLAI]"
        elif mode == "bytes":
            n = int(valeur)
            while len(c.tampon) < n and not c.eof and time.monotonic() < fin:
                self._lire(c, fin)
            data, c.tampon = c.tampon[:n], c.tampon[n:]
            if len(data) < n:
                etat = " [EOF]" if c.eof else " [DÉLAI]"
        elif mode == "eof":
            while not c.eof and time.monotonic() < fin:
                self._lire(c, fin)
            data, c.tampon = c.tampon, b""
            etat = " [EOF]" if c.eof else " [DÉLAI, toujours ouverte]"
        elif mode == "idle":
            calme = float(valeur)
            while not c.eof and time.monotonic() < fin:
                if not self._lire(c, min(fin, time.monotonic() + calme)):
                    break
            data, c.tampon = c.tampon, b""
            etat = " [EOF]" if c.eof else ""
        elif mode == "http":
            # En-têtes, puis corps selon Content-Length ; sans longueur : jusqu'à la fermeture.
            while b"\r\n\r\n" not in c.tampon and not c.eof and time.monotonic() < fin:
                self._lire(c, fin)
            i = c.tampon.find(b"\r\n\r\n")
            if i < 0:
                data, c.tampon = c.tampon, b""
                etat = " [EOF]" if c.eof else " [DÉLAI]"
            else:
                tete = c.tampon[:i + 4]
                m = re.search(rb"(?im)^content-length:\s*(\d+)\r$", tete)
                if m:
                    total = i + 4 + int(m.group(1))
                    while len(c.tampon) < total and not c.eof and time.monotonic() < fin:
                        self._lire(c, fin)
                    data, c.tampon = c.tampon[:total], c.tampon[total:]
                else:
                    while not c.eof and time.monotonic() < fin:
                        self._lire(c, fin)
                    data, c.tampon = c.tampon, b""
                    etat = " [EOF]" if c.eof else " [DÉLAI]"
        else:
            raise Echec("mode de réception inconnu : %s" % mode)
        if empreinte:
            # Empreinte de la forme normalisée (sans date ni port éphémère).
            norm = normaliser(echapper(data), self.regles).encode()
            # Avec --ecarts-voulus, la longueur aussi est prise après les règles des écarts
            # voulus (forme échappée) : un en-tête de longueur voulue différente n'y paraît plus.
            n = len(normaliser(echapper(data), REGLES_ECARTS)) if REGLES_ECARTS else len(data)
            self.note("recv %s : %d %s, sha256 %s%s" % (
                nom, n, "caractères (écarts voulus remplacés)" if REGLES_ECARTS else "octets",
                hashlib.sha256(norm).hexdigest()[:16], etat))
        else:
            self.note("recv %s :%s\n%s" % (nom, etat, echapper(data)))

    # -- commandes ------------------------------------------------------------------------
    def executer(self, ligne):
        if ligne.startswith("mark "):
            self.note("== %s" % ligne[5:])
            return
        try:
            mots = shlex.split(ligne, posix=True)
        except ValueError as e:
            raise Echec("ligne illisible (%s) : %s" % (e, ligne))
        cmd, args = mots[0], mots[1:]
        opts = {}
        pos = []
        for a in args:
            if re.match(r"^[a-z_]+=", a):
                k, v = a.split("=", 1)
                opts[k] = v
            else:
                pos.append(a)
        delai = float(opts.get("timeout", "5"))
        if cmd == "connect":
            nom = pos[0]
            port = self.ports[opts.get("port", "main")]
            c = Connexion()
            try:
                # from= : adresse source dans 127.0.0.0/8 (blocklist, quotas).
                src = (opts["from"], 0) if "from" in opts else None
                c.sock = socket.create_connection(("127.0.0.1", port), timeout=delai, source_address=src)
                c.sock.setblocking(True)
                self.note("connect %s : ouverte" % nom)
            except OSError as e:
                self.note("connect %s : refusée (%s)" % (nom, type(e).__name__))
                c.eof = True
            self.cnx[nom] = c
        elif cmd in ("send", "sendhex", "rtcm", "rtcm1005", "gga", "sendb64", "msm"):
            nom = pos[0]
            c = self.cnx[nom]
            if cmd == "send":
                data = octets(self.valeurs_sub(pos[1]))
            elif cmd == "sendhex":
                data = bytes.fromhex(pos[1])
            elif cmd == "sendb64":
                data = base64.b64decode(pos[1])
            elif cmd == "rtcm":
                n = int(opts.get("count", "1"))
                pause = float(opts.get("interval", "0"))
                for k in range(n):
                    self._envoyer(c, nom, trame_rtcm(int(pos[1]), int(pos[2]), k + int(opts.get("seed", "0"))))
                    if pause:
                        time.sleep(pause)
                return
            elif cmd == "msm":
                # msm NOM TYPE [seed=] [nsat=] [sigs=2,16] [cells=moitie] [short=N] [badcrc=1]
                data = trame_msm(int(pos[1]), int(opts.get("seed", "0")), int(opts.get("nsat", "8")),
                                 tuple(int(x) for x in opts.get("sigs", "2,16").split(",")),
                                 opts.get("cells"), int(opts.get("short", "0")))
                if opts.get("badcrc"):
                    data = data[:-1] + bytes([data[-1] ^ 1])
            elif cmd == "rtcm1005":
                data = trame_1005(float(pos[1]), float(pos[2]))
            else:
                data = nmea_gga(float(pos[1]), float(pos[2]),
                                alt=float(opts.get("alt", "100")), qualite=int(opts.get("quality", "1")))
            self._envoyer(c, nom, data)
        elif cmd == "recv":
            nom = pos[0]
            empreinte = "digest" in pos[1:]
            for mode in ("until", "bytes", "idle"):
                if mode in opts:
                    return self.recv(nom, mode, opts[mode], delai, empreinte)
            if "eof" in pos[1:]:
                return self.recv(nom, "eof", None, delai, empreinte)
            if "http" in pos[1:]:
                return self.recv(nom, "http", None, delai, empreinte)
            raise Echec("recv sans mode : %s" % ligne)
        elif cmd == "close":
            c = self.cnx.pop(pos[0])
            if c.sock:
                c.sock.close()
        elif cmd == "shutdown":
            c = self.cnx[pos[0]]
            if c.sock:
                try:
                    c.sock.shutdown(socket.SHUT_WR)
                except OSError:
                    pass
        elif cmd == "reset":
            # Coupure brutale : RST au lieu de FIN.
            c = self.cnx.pop(pos[0])
            if c.sock:
                c.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, b"\x01\x00\x00\x00\x00\x00\x00\x00")
                c.sock.close()
        elif cmd == "sleep":
            time.sleep(float(pos[0]))
        elif cmd == "install":
            self.installer(pos[0], pos[1])
            self.note("install %s -> %s" % (pos[0], pos[1]))
        elif cmd == "signal":
            self.caster.signal(pos[0])
            self.note("signal %s" % pos[0])
        elif cmd == "wait_exit":
            code = self.caster.attendre_fin(delai)
            self.note("fin du caster : %s" % ("toujours en marche" if code is None else "code %d" % code))
        elif cmd == "mark":
            self.note("== %s" % " ".join(pos))
        elif cmd == "listen":
            s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind(("127.0.0.1", self.ports[pos[1]]))
            s.listen(16)
            self.ecoutes[pos[0]] = s
        elif cmd == "accept":
            s = self.ecoutes[pos[0]]
            r, _, _ = select.select([s], [], [], delai)
            c = Connexion()
            if r:
                c.sock, _ = s.accept()
                self.note("accept %s : %s" % (pos[0], pos[1]))
            else:
                c.eof = True
                self.note("accept %s : aucune connexion" % pos[0])
            self.cnx[pos[1]] = c
        elif cmd == "repeat":
            n = int(pos[0])
            reste = ligne.split(None, 2)[2]
            for i in range(1, n + 1):
                # {i} : 1..N ; {i+K} : K+1..K+N
                self.executer(re.sub(r"\{i(?:\+(\d+))?\}",
                                     lambda m: str(i + int(m.group(1) or 0)), reste))
        else:
            raise Echec("commande inconnue : %s" % cmd)

    def valeurs_sub(self, texte):
        for k, v in self.valeurs.items():
            texte = texte.replace("@%s@" % k, str(v))
        return texte

    def _envoyer(self, c, nom, data):
        if c.sock is None:
            self.note("send %s : pas de connexion" % nom)
            return
        try:
            c.sock.sendall(data)
        except (BrokenPipeError, ConnectionResetError):
            # EPIPE ou ECONNRESET selon l'instant : même fait, la connexion est fermée.
            self.note("send %s : connexion fermée par le caster" % nom)
        except OSError as e:
            self.note("send %s : erreur %s" % (nom, type(e).__name__))

    def installer(self, source, dest):
        texte = (self.gabarits / source).read_bytes()
        for k, v in self.valeurs.items():
            texte = texte.replace(("@%s@" % k).encode(), str(v).encode())
        cible = self.travail / dest
        tmp = cible.with_name(cible.name + ".tmp")
        tmp.write_bytes(texte)
        os.replace(tmp, cible)

    def fermer(self):
        for c in self.cnx.values():
            if c.sock:
                c.sock.close()
        for s in self.ecoutes.values():
            s.close()


REGLES_ECARTS = []  # règles de --ecarts-voulus (vide sans l'option)


def charger_normalisation(chemin):
    regles = []
    for ligne in chemin.read_text().splitlines():
        if not ligne.strip() or ligne.startswith("#"):
            continue
        motif, _, rempl = ligne.partition("\t=>\t")
        regles.append((re.compile(motif, re.M), rempl))
    return regles


def normaliser(texte, regles):
    for motif, rempl in regles:
        texte = motif.sub(rempl, texte)
    return texte


def lire_scenario(chemin):
    lignes = []
    entete = {}
    for brut in chemin.read_text().splitlines():
        s = brut.strip()
        if not s:
            continue
        if s.startswith("#"):
            m = re.match(r"#\s*(config|journaux|titre|args)\s*:\s*(.*)$", s)
            if m:
                entete[m.group(1)] = m.group(2).strip()
            continue
        lignes.append(s)
    return entete, lignes


def jouer(scenario, binaire, gabarits, travail, args, regles, ligne_commande=None):
    entete, lignes = lire_scenario(scenario)
    if travail.exists():
        shutil.rmtree(travail)
    travail.mkdir(parents=True)
    base = args.port_base
    ports = {"main": base, "adm": base + 1, "proxy": base + 2, "aux1": base + 3, "aux2": base + 4}
    valeurs = {"PORT": ports["main"], "ADMPORT": ports["adm"], "PROXYPORT": ports["proxy"],
               "AUX1": ports["aux1"], "AUX2": ports["aux2"], "WORK": travail}
    # Copie des gabarits de configuration, avec les ports du banc.
    for f in sorted(gabarits.iterdir()):
        if f.is_file():
            texte = f.read_bytes()
            for k, v in valeurs.items():
                texte = texte.replace(("@%s@" % k).encode(), str(v).encode())
            (travail / f.name).write_bytes(texte)
    config = entete.get("config", "caster.yaml")
    extra = shlex.split(entete.get("args", ""))
    commande = [a.replace("{config}", str(travail / config))
                for a in shlex.split(ligne_commande or args.commande)]
    commande = [binaire if a == "{bin}" else a for a in commande] + extra
    caster = Caster(commande, travail, ports)
    joueur = Joueur(caster, travail, gabarits, ports, valeurs, regles)
    if not caster.demarrer():
        caster.arreter()
        joueur.note("démarrage : échec (code %s)" % caster.code)
    else:
        joueur.note("démarrage : prêt")
        try:
            for ligne in lignes:
                joueur.executer(ligne)
        except Echec as e:
            joueur.note("ERREUR DU SCÉNARIO : %s" % e)
        finally:
            joueur.fermer()
            # Toujours arrêter le caster, même si le banc lui-même échoue.
            code = caster.arreter()
        joueur.note("arrêt (SIGTERM) : code %s" % code)
    # Journaux utiles : ceux que le scénario nomme (par défaut le journal d'accès). Suffixe
    # « :trie » : lignes normalisées puis triées (l'ordre de deux événements simultanés, propre à
    # l'ordonnancement interne du caster, n'est alors pas comparé ; leur contenu l'est).
    for nom in entete.get("journaux", "access.log").split():
        nom, _, mode = nom.partition(":")
        p = travail / nom
        contenu = p.read_text(errors="replace") if p.exists() else "(absent)\n"
        contenu = contenu.replace(str(travail), "<travail>")
        if mode == "trie":
            contenu = "".join(sorted(normaliser(contenu, regles).splitlines(True)))
        joueur.note("journal %s%s :\n%s" % (nom, " (lignes triées)" if mode == "trie" else "", contenu))
    texte = "\n".join(joueur.lignes) + "\n"
    # Le dossier de travail diffère entre A et B : il est remplacé par <travail>.
    texte = texte.replace(str(travail), "<travail>")
    (travail / "transcription-brute.txt").write_text(texte)
    norm = normaliser(texte, regles)
    (travail / "transcription.txt").write_text(norm)
    return entete.get("titre", scenario.stem), norm, joueur.recus


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--a", help="binaire du caster A (la référence)")
    ap.add_argument("--b", help="binaire du caster B (celui qu'on valide)")
    ap.add_argument("--config-a", default=str(ICI / "config" / "rtkc"))
    ap.add_argument("--config-b", default=str(ICI / "config" / "rtkc"))
    ap.add_argument("--commande", default="{bin} -c {config}",
                    help="ligne de commande ({bin}, {config} remplacés) ; défaut : %(default)s")
    ap.add_argument("--commande-a", help="ligne de commande propre à A (défaut : --commande)")
    ap.add_argument("--commande-b", help="ligne de commande propre à B (défaut : --commande)")
    ap.add_argument("--scenarios", default="*", help="motif des fichiers de banc/scenarios/")
    ap.add_argument("--sortie", default="banc-sortie", help="dossier de travail et des résultats")
    ap.add_argument("--port-base", type=int, default=24100)
    ap.add_argument("--normalisation", default=str(ICI / "normalisation.txt"))
    ap.add_argument("--ecarts-voulus", help="règles en plus (même format), pour des écarts voulus et "
                    "nommés (banc/ecarts-voulus.txt) : le résultat brut se lit sans cette option")
    ap.add_argument("--enregistrer", help="écrit les transcriptions de A dans ce dossier (oracle)")
    ap.add_argument("--oracle", help="compare B aux transcriptions enregistrées dans ce dossier")
    args = ap.parse_args()

    regles = charger_normalisation(pathlib.Path(args.normalisation))
    if args.ecarts_voulus:
        REGLES_ECARTS.extend(charger_normalisation(pathlib.Path(args.ecarts_voulus)))
        regles += REGLES_ECARTS
    sortie = pathlib.Path(args.sortie).resolve()
    sortie.mkdir(parents=True, exist_ok=True)
    scenarios = sorted((ICI / "scenarios").glob(args.scenarios + ".scn"))
    if not scenarios:
        sys.exit("aucun scénario")

    ecarts = 0
    resultats = []
    for sc in scenarios:
        nom = sc.stem
        ta = tb = None
        (sortie / (nom + ".diff")).unlink(missing_ok=True)
        if args.a:
            titre, ta, ra = jouer(sc, os.path.abspath(args.a), pathlib.Path(args.config_a).resolve(),
                                  sortie / "a" / nom, args, regles, args.commande_a)
            if args.enregistrer:
                d = pathlib.Path(args.enregistrer)
                d.mkdir(parents=True, exist_ok=True)
                (d / (nom + ".txt")).write_text(ta)
        if args.oracle:
            ta = (pathlib.Path(args.oracle) / (nom + ".txt")).read_text()
            # Règles des écarts voulus appliquées aussi à l'enregistrement : une règle ajoutée
            # après lui vaut des deux côtés sans le refaire (elles doivent rester idempotentes).
            ta = normaliser(ta, REGLES_ECARTS)
        if args.b:
            titre, tb, rb = jouer(sc, os.path.abspath(args.b), pathlib.Path(args.config_b).resolve(),
                                  sortie / "b" / nom, args, regles, args.commande_b)
        if ta is not None and tb is not None:
            if ta == tb:
                etat = "IDENTIQUE"
            else:
                etat = "ÉCART"
                ecarts += 1
                diff = difflib.unified_diff(ta.splitlines(True), tb.splitlines(True), "A/" + nom, "B/" + nom)
                (sortie / (nom + ".diff")).write_text("".join(diff))
            octs = len(ta.encode())
            recus = "" if not args.b else ", %d octets reçus de B" % rb
            resultats.append("%-24s %-10s transcription de %6d octets%s" % (nom, etat, octs, recus))
        else:
            resultats.append("%-28s %s" % (nom, "enregistré" if ta is not None else "joué"))
        print(resultats[-1], flush=True)
    (sortie / "resultats.txt").write_text("\n".join(resultats) + "\n")
    if args.b and (args.a or args.oracle):
        print("banc : %d scénario(s), %d écart(s)" % (len(scenarios), ecarts))
    sys.exit(1 if ecarts else 0)


if __name__ == "__main__":
    main()
