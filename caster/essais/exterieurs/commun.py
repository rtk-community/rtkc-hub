#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Outils communs des essais extérieurs : le caster est une boîte noire, lancée sur 127.0.0.1.

Rien ici ne lit le code du caster : seulement ses fichiers de configuration (docs/contrats/) et
ce qu'il répond sur le réseau. Bibliothèque standard seulement. Tous les mots de passe sont
factices et faits pour ces essais.
"""
import base64
import math
import os
import shutil
import signal
import socket
import ssl
import subprocess
import tempfile
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
RACINE = os.path.dirname(os.path.dirname(ICI))
BINAIRE = os.environ.get("CASTER_BINAIRE", os.path.join(RACINE, "build", "caster"))
HOTE = "127.0.0.1"

# Comptes d'essai, visiblement factices.
ROVER_NOM = "rover-essai"
ROVER_MDP = "mdp-factice-rover"
SOURCE_MDP = "mdp-factice-source"

# Bases simulées : nom, numéro de station RTCM, latitude, longitude.
BASES = [("BASE1", 1, 48.85, 2.35), ("BASE2", 2, 45.76, 4.84)]


# --------------------------------------------------------------------------- RTCM

def crc24q(donnees):
    crc = 0
    for octet in donnees:
        crc ^= octet << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


_TABLE_CRC = []
for _i in range(256):
    _c = _i << 16
    for _ in range(8):
        _c <<= 1
        if _c & 0x1000000:
            _c ^= 0x1864CFB
    _TABLE_CRC.append(_c & 0xFFFFFF)


def crc24q_vite(donnees):
    crc = 0
    table = _TABLE_CRC
    for octet in donnees:
        crc = ((crc << 8) & 0xFFFFFF) ^ table[(crc >> 16) ^ octet]
    return crc


class Bits:
    """Écrit des champs de bits, poids fort d'abord."""

    def __init__(self):
        self.valeur = 0
        self.longueur = 0

    def u(self, valeur, bits):
        self.valeur = (self.valeur << bits) | (valeur & ((1 << bits) - 1))
        self.longueur += bits
        return self

    def octets(self):
        reste = (-self.longueur) % 8
        return ((self.valeur << reste).to_bytes((self.longueur + reste) // 8, "big"))


def trame(charge):
    """Trame RTCM 3 : D3, longueur sur 10 bits, charge, CRC-24Q."""
    assert len(charge) <= 1023
    tete = bytes([0xD3, (len(charge) >> 8) & 3, len(charge) & 0xFF]) + charge
    crc = crc24q_vite(tete)
    return tete + bytes([crc >> 16, (crc >> 8) & 0xFF, crc & 0xFF])


def ecef(lat, lon, h):
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo),
            (n * (1 - e2) + h) * math.sin(la))


def rtcm1005(station, lat, lon, h=100.0):
    x, y, z = (int(round(v * 10000)) for v in ecef(lat, lon, h))
    b = Bits()
    b.u(1005, 12).u(station, 12).u(0, 6).u(1, 1).u(1, 1).u(1, 1).u(0, 1)
    b.u(x, 38).u(1, 1).u(0, 1).u(y, 38).u(0, 2).u(z, 38)
    return trame(b.octets())


def rtcm_msm4(type_message, station, epoque_ms, satellites=(2, 5, 7, 13, 15, 21, 27, 30), signaux=(2, 16),
              graine=0):
    """Message MSM4 (1074 GPS, 1084 GLONASS, 1094 Galileo…) bien formé, mesures inventées."""
    b = Bits()
    b.u(type_message, 12).u(station, 12).u(epoque_ms, 30).u(0, 1).u(0, 3).u(0, 7).u(0, 2).u(0, 2).u(0, 1).u(0, 3)
    masque = 0
    for s in satellites:
        masque |= 1 << (64 - s)
    b.u(masque, 64)
    masque = 0
    for s in signaux:
        masque |= 1 << (32 - s)
    b.u(masque, 32)
    cellules = len(satellites) * len(signaux)
    b.u((1 << cellules) - 1, cellules)
    for i, _ in enumerate(satellites):
        b.u(67 + (i * 3) % 20, 8)
    for i, _ in enumerate(satellites):
        b.u((graine * 7 + i * 101) % 1024, 10)
    for i in range(cellules):
        b.u((graine * 13 + i * 97) % 16384 - 8192, 15)
    for i in range(cellules):
        b.u((graine * 31 + i * 1009) % 2097152 - 1048576, 22)
    for i in range(cellules):
        b.u(10, 4)
    for i in range(cellules):
        b.u(0, 1)
    for i in range(cellules):
        b.u(35 + i % 15, 6)
    return trame(b.octets())


def lot_base(station, lat, lon, seconde):
    """Ce qu'une base envoie en une seconde : 1005 toutes les 5 s, et trois MSM4."""
    epoque = epoque_maintenant()
    lot = b""
    if seconde % 5 == 0:
        lot += rtcm1005(station, lat, lon)
    lot += rtcm_msm4(1074, station, epoque, graine=seconde)
    lot += rtcm_msm4(1084, station, (epoque + 10800000) % 86400000 | ((seconde // 86400 % 7) << 27),
                     satellites=(1, 2, 8, 9, 15, 17), graine=seconde)
    lot += rtcm_msm4(1094, station, epoque, satellites=(1, 4, 9, 11, 12, 19, 24), signaux=(2, 22),
                     graine=seconde)
    return lot


def epoque_de(bloc):
    """Époque (ms) d'une trame MSM : les 30 bits qui suivent le type et la station."""
    return int.from_bytes(bloc[6:10], "big") >> 2


def epoque_maintenant():
    """Époque que `lot_base` écrit dans une trame 1074 envoyée maintenant."""
    return (int(time.time() * 1000) + 18000) % 604800000


def decoupe(donnees):
    """Rend (trames valides [(type, station, octets)], octets hors trame ou au CRC faux)."""
    trames, rebut, i, n = [], 0, 0, len(donnees)
    while i < n:
        if donnees[i] != 0xD3 or i + 6 > n:
            rebut += 1
            i += 1
            continue
        longueur = ((donnees[i + 1] & 3) << 8) | donnees[i + 2]
        fin = i + 3 + longueur + 3
        if fin > n:
            rebut += 1
            i += 1
            continue
        bloc = donnees[i:fin]
        if crc24q_vite(bloc[:-3]) != int.from_bytes(bloc[-3:], "big"):
            rebut += 1
            i += 1
            continue
        type_message = station = 0
        if longueur >= 3:
            type_message = (bloc[3] << 4) | (bloc[4] >> 4)
            station = ((bloc[4] & 0xF) << 8) | bloc[5]
        trames.append((type_message, station, bloc))
        i = fin
    return trames, rebut


def gga(lat, lon, alt=100.0, qualite=1):
    def dm(v, largeur):
        v = abs(v)
        d = int(v)
        return "%0*d%07.4f" % (largeur, d, (v - d) * 60)
    t = time.gmtime()
    corps = "GPGGA,%02d%02d%02d.00,%s,%s,%s,%s,%d,10,1.0,%.1f,M,0.0,M,," % (
        t.tm_hour, t.tm_min, t.tm_sec, dm(lat, 2), "N" if lat >= 0 else "S", dm(lon, 3),
        "E" if lon >= 0 else "W", qualite, alt)
    somme = 0
    for c in corps.encode():
        somme ^= c
    return "$%s*%02X" % (corps, somme)


# --------------------------------------------------------------------------- caster

def empreinte(mot_de_passe):
    r = subprocess.run(["openssl", "passwd", "-6", "-salt", "selessai", mot_de_passe], capture_output=True,
                       text=True, check=True)
    return r.stdout.strip()


def port_libre_base(base, nombre=4):
    """Vérifie que `nombre` ports à partir de `base` sont libres sur 127.0.0.1."""
    for p in range(base, base + nombre):
        s = socket.socket()
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            s.bind((HOTE, p))
        finally:
            s.close()


class Caster:
    """Un caster lancé dans un dossier temporaire. `port` en clair, `port + 1` en TLS."""

    def __init__(self, port, comptes=False, bases=BASES, options="", tls=True, prefixe=None, sources_joker=False,
                 dossier=None, hors_near=()):
        self.port = port
        self.port_tls = port + 1 if tls else None
        self.comptes = comptes
        self.bases = list(bases)
        self.dossier = dossier or tempfile.mkdtemp(prefix="essais-ext-")
        os.makedirs(self.dossier, exist_ok=True)
        self.proc = None
        self.prefixe = prefixe
        d = self.dossier
        yaml = "listen:\n  - port: %d\n    ip: 127.0.0.1\n    queue_size: 4000\n" % port
        if tls:
            subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                            "-nodes", "-keyout", os.path.join(d, "cle.pem"), "-out", os.path.join(d, "cert.pem"),
                            "-days", "2", "-subj", "/CN=127.0.0.1",
                            "-addext", "subjectAltName=IP:127.0.0.1,DNS:localhost"],
                           check=True, capture_output=True)
            os.chmod(os.path.join(d, "cle.pem"), 0o600)
            yaml += ("  - port: %d\n    ip: 127.0.0.1\n    queue_size: 4000\n    tls: true\n"
                     "    tls_full_certificate_chain: cert.pem\n    tls_private_key: cle.pem\n" % (port + 1))
        yaml += ("source_auth_file: source.auth\nsourcetable_file: sourcetable.dat\n"
                 "access_log: access.log\nlog: caster.log\nlog_level: INFO\n")
        if comptes:
            yaml += "rover_auth_file: rover.auth\n"
            with open(os.path.join(d, "rover.auth"), "w") as f:
                f.write("user:%s:%s:-1:*\n" % (ROVER_NOM, empreinte(ROVER_MDP)))
        yaml += options
        with open(os.path.join(d, "caster.yaml"), "w") as f:
            f.write(yaml)
        with open(os.path.join(d, "sourcetable.dat"), "w") as f:
            f.write("CAS;essai.invalid;%d;Essais;Essais;0;FRA;48.85;2.35;0.0.0.0;0;http://essai.invalid/\n" % port)
            f.write("NET;ESSAI;Essais;B;N;http://essai.invalid;http://essai.invalid;essai@essai.invalid;none\n")
            for nom, _, lat, lon in self.bases:
                f.write("STR;%s;Essai;RTCM 3.3;1005(5),1074(1),1084(1),1094(1);2;GPS+GLO+GAL;ESSAI;FRA;%.2f;%.2f;"
                        "0;0;Essai;none;B;N;9600;\n" % (nom, lat, lon))
            for nom in hors_near:
                f.write("STR;%s;Essai;RTCM 3.3;1005(5),1074(1),1084(1),1094(1);2;GPS+GLO+GAL;ESSAI;FRA;48.85;2.35;"
                        "0;0;Essai;none;B;N;9600;no-near\n" % nom)
            f.write("STR;NEAR;Base la plus proche;RTCM 3.3;1005(5),1074(1),1084(1),1094(1);2;GPS+GLO+GAL;ESSAI;"
                    "FRA;46.00;2.00;1;0;Essai;none;B;N;9600;\n")
        with open(os.path.join(d, "source.auth"), "w") as f:
            if sources_joker:
                f.write("*:source:%s\n" % SOURCE_MDP)
            for nom in [b[0] for b in self.bases] + list(hors_near):
                f.write("%s:source:%s\n" % (nom, SOURCE_MDP))

    @property
    def cert(self):
        return os.path.join(self.dossier, "cert.pem")

    def lancer(self):
        sortie = open(os.path.join(self.dossier, "sortie.txt"), "ab")
        commande = [BINAIRE, "-c", os.path.join(self.dossier, "caster.yaml")]
        if self.prefixe:
            commande = list(self.prefixe) + commande
        self.proc = subprocess.Popen(commande, cwd=self.dossier, stdout=sortie, stderr=sortie,
                                     stdin=subprocess.DEVNULL)
        fin = time.time() + 10
        while time.time() < fin:
            if self.proc.poll() is not None:
                raise RuntimeError("le caster s'est arrêté au démarrage : " + self.lire("sortie.txt")[-500:])
            try:
                socket.create_connection((HOTE, self.port), timeout=1).close()
                return self
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("le caster n'écoute pas")

    def pid(self):
        """PID du caster lui-même (derrière un préfixe comme systemd-run, c'est un enfant)."""
        return self.proc.pid

    def vivant(self):
        return self.proc is not None and self.proc.poll() is None

    def arreter(self):
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        return self.proc.returncode if self.proc else None

    def lire(self, nom):
        try:
            with open(os.path.join(self.dossier, nom), errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def taille_journal(self):
        try:
            return os.path.getsize(os.path.join(self.dossier, "caster.log"))
        except OSError:
            return 0

    def journal_depuis(self, position):
        try:
            with open(os.path.join(self.dossier, "caster.log"), errors="replace") as f:
                f.seek(position)
                return f.read()
        except OSError:
            return ""

    def effacer(self):
        shutil.rmtree(self.dossier, ignore_errors=True)


def rss_ko(pid):
    try:
        with open("/proc/%d/status" % pid) as f:
            for ligne in f:
                if ligne.startswith("VmRSS:"):
                    return int(ligne.split()[1])
    except OSError:
        pass
    return 0


def cpu_s(pid):
    try:
        with open("/proc/%d/stat" % pid) as f:
            champs = f.read().rsplit(")", 1)[1].split()
        return (int(champs[11]) + int(champs[12])) / os.sysconf("SC_CLK_TCK")
    except OSError:
        return 0.0


def descripteurs(pid):
    try:
        return len(os.listdir("/proc/%d/fd" % pid))
    except OSError:
        return 0


# --------------------------------------------------------------------------- sources et rover témoin

def basic(nom, mot_de_passe):
    return base64.b64encode(("%s:%s" % (nom, mot_de_passe)).encode()).decode()


def ouvrir(port, tls=False, delai=10):
    s = socket.create_connection((HOTE, port), timeout=delai)
    if tls:
        contexte = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        contexte.check_hostname = False
        contexte.verify_mode = ssl.CERT_NONE
        s = contexte.wrap_socket(s)
    return s


def lire_tete(s, delai=10):
    """Lit jusqu'à la ligne vide. Rend (en-tête, reste déjà lu)."""
    s.settimeout(delai)
    d = b""
    while b"\r\n\r\n" not in d:
        try:
            x = s.recv(4096)
        except (socket.timeout, ssl.SSLError, OSError):
            break
        if not x:
            break
        d += x
    tete, _, reste = d.partition(b"\r\n\r\n")
    return tete, reste


class Source(threading.Thread):
    """Une base simulée (NTRIP 1, `SOURCE`) : un lot par seconde, jusqu'à `arreter()`."""

    def __init__(self, port, nom, station, lat, lon, periode=1.0):
        super().__init__(daemon=True)
        self.port, self.nom, self.station, self.lat, self.lon = port, nom, station, lat, lon
        self.periode = periode
        self.fin = threading.Event()
        self.acceptee = threading.Event()
        self.reponse = b""
        self.envoyes = 0

    def run(self):
        try:
            s = ouvrir(self.port)
            s.sendall(("SOURCE %s /%s\r\nSource-Agent: NTRIP essais-exterieurs\r\n\r\n" % (SOURCE_MDP, self.nom)).encode())
            self.reponse, _ = lire_tete(s, 5)
            if not self.reponse.startswith(b"ICY 200"):
                return
            self.acceptee.set()
            seconde = 0
            while not self.fin.wait(self.periode):
                lot = lot_base(self.station, self.lat, self.lon, seconde)
                s.sendall(lot)
                self.envoyes += len(lot)
                seconde += 1
            s.close()
        except OSError:
            pass

    def arreter(self):
        self.fin.set()
        self.join(5)


def lancer_sources(port, bases=BASES):
    sources = [Source(port, *b) for b in bases]
    for s in sources:
        s.start()
    for s in sources:
        if not s.acceptee.wait(5):
            raise RuntimeError("source %s refusée : %r" % (s.nom, s.reponse))
    return sources


class Temoin(threading.Thread):
    """Rover honnête (NTRIP 1) qui compte ce qu'il reçoit : sert à dire « les autres rovers
    continuent d'être servis » pendant un abus. `trous` : plus long silence vu, en secondes."""

    def __init__(self, port, point="BASE1", compte=False):
        super().__init__(daemon=True)
        self.port, self.point, self.compte = port, point, compte
        self.fin = threading.Event()
        self.octets = 0
        self.trames = 0
        self.rebut = 0
        self.plus_long_silence = 0.0
        self.coupe = False
        self.tete = b""
        self.pret = threading.Event()

    def run(self):
        try:
            s = ouvrir(self.port)
            requete = "GET /%s HTTP/1.0\r\nUser-Agent: NTRIP temoin/1.0\r\n" % self.point
            if self.compte:
                requete += "Authorization: Basic %s\r\n" % basic(ROVER_NOM, ROVER_MDP)
            s.sendall((requete + "\r\n").encode())
            self.tete, reste = lire_tete(s, 5)
            self.pret.set()
            s.settimeout(0.5)
            tampon = reste
            dernier = time.time()
            while not self.fin.is_set():
                try:
                    x = s.recv(65536)
                except socket.timeout:
                    self.plus_long_silence = max(self.plus_long_silence, time.time() - dernier)
                    continue
                if not x:
                    self.coupe = True
                    break
                maintenant = time.time()
                self.plus_long_silence = max(self.plus_long_silence, maintenant - dernier)
                dernier = maintenant
                self.octets += len(x)
                tampon += x
                # Découpe au fil de l'eau : une trame incomplète en fin de tampon attend sa suite.
                i = 0
                while len(tampon) - i >= 6:
                    if tampon[i] != 0xD3:
                        self.rebut += 1
                        i += 1
                        continue
                    fin_trame = i + 6 + (((tampon[i + 1] & 3) << 8) | tampon[i + 2])
                    if fin_trame > len(tampon):
                        break
                    if crc24q_vite(tampon[i:fin_trame - 3]) == int.from_bytes(tampon[fin_trame - 3:fin_trame], "big"):
                        self.trames += 1
                        i = fin_trame
                    else:
                        self.rebut += 1
                        i += 1
                tampon = tampon[i:]
            s.close()
        except OSError:
            self.coupe = True
            self.pret.set()

    def arreter(self):
        self.fin.set()
        self.join(5)

    def releve(self):
        return (self.octets, self.plus_long_silence, self.coupe)


def lever_limite_fichiers(voulu=65536):
    import resource
    souple, dur = resource.getrlimit(resource.RLIMIT_NOFILE)
    for cible in (max(voulu, dur), dur):
        try:
            resource.setrlimit(resource.RLIMIT_NOFILE, (cible, max(cible, dur)))
            break
        except (ValueError, OSError):
            continue
    return resource.getrlimit(resource.RLIMIT_NOFILE)[0]


def tuer(proc, delai=3):
    """Arrête un processus que nous avons lancé (par son PID seulement)."""
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(delai)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
