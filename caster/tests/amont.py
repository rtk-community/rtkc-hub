#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais du relais amont (docs/extensions/relais-amont.md) contre le binaire.

    python3 -I tests/amont.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Tout se passe sur 127.0.0.1 : jamais de connexion à un caster extérieur. Instances :

- « relais-caster » : un second caster (B, même binaire, sans lanceur) sert BASE1 à des comptes
  de rovers ; le caster essayé (A) la relaie en NTRIP 2 (chunked) et en NTRIP 1 avec les
  identifiants d'un fichier 0600 ; source de B coupée : rovers de A coupés, nouvel essai, reprise ;
  mauvais mot de passe : 401 et attentes croissantes ;
- « relais-faux » : un faux caster en Python (requête exacte, Authorization, jeton anti-boucle,
  GGA reçues ; réponses chunked, ICY, 401, 404, sourcetable, amont muet), attentes croissantes
  plafonnées, silence de l'amont, rechargement qui ajoute et retire un relais, fichier
  d'identifiants devenu illisible (anciens gardés), événements (raisons de la liste, aucun
  secret), métriques ;
- « relais-boucle » : relais vers ce caster lui-même sous un nom (résolveur d'essai) : refus 404
  par le jeton, WARNING ; `--check` refuse la boucle écrite en clair et le fichier
  d'identifiants lisible par d'autres.

Dans chaque instance : identifiants jamais dans les journaux ni les événements. Ports :
CASTER_ESSAI_PORT + 0 à + 3. Bibliothèque standard seulement.
"""
import importlib.util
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

_ici = os.path.dirname(os.path.abspath(__file__))


def _charger(nom, fichier):
    spec = importlib.util.spec_from_file_location(nom, os.path.join(_ici, fichier))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


S = _charger("service", "service.py")
EV = _charger("evenements", "evenements.py")
EV.S = S  # une seule liste d'échecs
verifie = S.verifie

PORT_A = S.PORT
PORT_B = S.PORT + 1
PORT_FAUX = S.PORT + 2
EV.PORT = PORT_A

MDP_RELAIS = "mdp-rover-alice"                        # compte alice de B (S.H_ALICE)
S_FAUX_MDP = "mdp-sentinelle-relais-faux-7Hq3Zt9Lw2"   # mauvais mot de passe envoyé à B
S_AMONT = "mdp-sentinelle-relais-amont-4Kx8Np2Vd6"     # mot de passe envoyé au faux caster
S_NOUVEAU = "mdp-sentinelle-relais-nouveau-9Rb5Wq1Tm3"  # après rechargement
SECRETS = [MDP_RELAIS, S_FAUX_MDP, S_AMONT, S_NOUVEAU,
           S.b64("alice", MDP_RELAIS), S.b64("alice", S_FAUX_MDP), S.b64("relais", S_AMONT),
           S.b64("relais", S_NOUVEAU), "mdp-essai-un"]

CONFIG_A = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
ntripcli_default_read_timeout: 4
ban_failures: 0
%s"""
CONFIG_B = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
rover_auth_file: rover.auth
access_log: access.log
log: caster.log
log_level: INFO
ban_failures: 0
""" % PORT_B
EVENEMENTS = "events_socket: evt/prise\nevents_key_file: cles\nevents_name: essai\nmetrics: true\nadmin_user: chef\n"
AUTH_A = "chef:surveillant:mdp-essai-admin-relais\nBASE1:base1:mdp-essai-un\n"
STR = "STR;%s;Relais;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"


def relais(local, montage, port, version=2, fichier="relais.id", autre="", silence=2):
    return ("  - host: 127.0.0.1\n    port: %d\n    mountpoint: %s\n    local_mountpoint: %s\n"
            "    credentials_file: %s\n    ntrip_version: %d\n    retry_delay_min: 1\n    retry_delay_max: 4\n"
            "    silence_timeout: %d\n%s" % (port, montage, local, fichier, version, silence * S.LENT, autre))


def ecrire_id(travail, nom, texte, mode=0o600):
    p = os.path.join(travail, nom)
    if os.path.exists(p):
        os.chmod(p, 0o600)
    with open(p + ".tmp", "w") as f:
        f.write(texte)
    os.chmod(p + ".tmp", mode)
    os.replace(p + ".tmp", p)


def rover1(montage, port=PORT_A):
    """Rover NTRIP 1 (flux brut) ; rend (socket, en-tête lu)."""
    r = S.cnx(port)
    r.sendall(("GET /%s HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n" % montage).encode())
    d, _ = S.lire(r, 3, jusqua=b"\r\n\r\n")
    return r, d


def rover_servi(montage, delai=10):
    """Rover accepté (ICY 200) sur `montage` de A, réessayé tant que la base n'existe pas."""
    fin = time.monotonic() + delai * S.LENT
    while True:
        r, d = rover1(montage)
        if d.startswith(b"ICY 200 OK") or time.monotonic() > fin:
            return r, d
        r.close()
        time.sleep(0.2)


def recoit(r, motif, delai=5):
    d, _ = S.lire(r, delai, jusqua=motif)
    return motif in d


def coupe(r, delai=5):
    _, e = S.lire(r, delai)
    return e == "EOF"


def attentes(travail, local):
    return [int(x) for x in re.findall(r"relay %s: next attempt in (\d+) s" % re.escape(local), S.journal(travail))]


def page_metriques():
    d, _ = S.requete("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: x\r\nAuthorization: Basic %s\r\n\r\n"
                     % S.b64("surveillant", "mdp-essai-admin-relais"), port=PORT_A)
    return d.decode("latin-1", "replace")


# ---------------------------------------------------------------------------------------------
# Faux caster amont

RTCM2 = b"fYZab@[q`Q\x7f}LmfYZab@[q`Q\x7f}LmfYZab@[q`Q\x7f}Lm"  # 42 octets
FLUX = b"".join(S.trame(1077, 40, g) for g in range(3))


class Faux:
    """Faux caster sur 127.0.0.1:PORT_FAUX. Garde chaque requête reçue (chemin, en-têtes, octets
    reçus après la requête) ; répond selon le point de montage demandé."""

    def __init__(self):
        self.requetes = []
        self.verrou = threading.Lock()
        self.fin = threading.Event()
        self.prise = socket.socket()
        self.prise.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.prise.bind(("127.0.0.1", PORT_FAUX))
        self.prise.listen(16)
        self.prise.settimeout(0.1)
        self.fils = []
        self.fil = threading.Thread(target=self.tourner, daemon=True)
        self.fil.start()

    def tourner(self):
        while not self.fin.is_set():
            try:
                c, _ = self.prise.accept()
            except OSError:
                continue
            t = threading.Thread(target=self.servir, args=(c,), daemon=True)
            t.start()
            self.fils.append(t)

    def servir(self, c):
        c.settimeout(0.1)
        brut = b""
        fin = time.monotonic() + 5 * S.LENT
        while b"\r\n\r\n" not in brut and time.monotonic() < fin and not self.fin.is_set():
            try:
                d = c.recv(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            if not d:
                break
            brut += d
        tete, _, reste = brut.partition(b"\r\n\r\n")
        lignes = tete.decode("latin-1").split("\r\n")
        chemin = lignes[0].split(" ")[1] if len(lignes[0].split(" ")) > 1 else ""
        entetes = {}
        for l in lignes[1:]:
            k, _, v = l.partition(":")
            entetes[k.strip().lower()] = v.strip()
        q = {"ligne": lignes[0], "chemin": chemin, "entetes": entetes, "brut": tete + b"\r\n\r\n",
             "apres": bytearray(reste), "fermee": threading.Event()}
        with self.verrou:
            self.requetes.append(q)
        m = chemin.lstrip("/")
        try:
            if m in ("CHUNK", "AJOUT"):
                c.sendall(b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n"
                          b"Transfer-Encoding: chunked\r\nCache-Control: no-store\r\n\r\n")
                self.pousser(c, q, lambda o: b"%x\r\n%s\r\n" % (len(o), o))
            elif m == "ICY":
                c.sendall(b"ICY 200 OK\r\n\r\n")
                self.pousser(c, q, lambda o: o)
            elif m == "RTCM2":
                # NTRIP 1 sans en-têtes, flux RTCM 2 (0x66 « f », octets 0x40 à 0x7F, pas de fin de
                # ligne) : un seul envoi, puis plus rien.
                c.sendall(b"ICY 200 OK\r\n" + RTCM2)
                self.pousser(c, q, None)
            elif m == "MUET":
                c.sendall(b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n\r\n")
                self.pousser(c, q, None)
            elif m == "REFUS":
                c.sendall(b"HTTP/1.1 401 Unauthorized\r\nNtrip-Version: Ntrip/2.0\r\n"
                          b"WWW-Authenticate: Basic realm=\"/REFUS\"\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
            elif m == "TABLE":
                c.sendall(b"SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\n"
                          b"STR;AUTRE;x;RTCM 3.3;;2;GPS;E;FRA;48;2;0;0;E;none;B;N;0;\r\nENDSOURCETABLE\r\n")
            else:
                c.sendall(b"HTTP/1.1 404 Not Found\r\nNtrip-Version: Ntrip/2.0\r\nContent-Length: 0\r\n"
                          b"Connection: close\r\n\r\n")
        except OSError:
            pass
        q["fermee"].set()
        c.close()

    def pousser(self, c, q, coder):
        """Envoie FLUX toutes les 0,2 s (rien si `coder` est None), garde ce que le caster envoie
        (GGA), jusqu'à la fermeture par le caster ou l'arrêt."""
        prochain = 0.0
        while not self.fin.is_set():
            if coder is not None and time.monotonic() >= prochain:
                c.sendall(coder(FLUX))
                prochain = time.monotonic() + 0.2
            try:
                d = c.recv(4096)
            except socket.timeout:
                continue
            if not d:
                return
            q["apres"] += d

    def de(self, montage):
        with self.verrou:
            return [q for q in self.requetes if q["chemin"] == "/" + montage]

    def attendre(self, montage, n=1, delai=10):
        fin = time.monotonic() + delai * S.LENT
        while time.monotonic() < fin:
            if len(self.de(montage)) >= n:
                return True
            time.sleep(0.05)
        return False

    def arreter(self):
        self.fin.set()
        self.prise.close()
        for t in self.fils:
            t.join(5)
        self.fil.join(5)


# ---------------------------------------------------------------------------------------------
# Instance « relais-caster » : A relaie BASE1 du caster B.

def scenarios_caster(travail, proc):
    tb = scenarios_caster.travail_b
    src = S.cnx(PORT_B)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    d, _ = S.lire(src, 3, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "caster : source de B acceptée (%r)" % d)
    # Les relais de A (NTRIP 2 et 1) essaient toutes les 1 à 4 s : BASE1 vient d'arriver.
    r2, d2 = rover_servi("RELAIS2")
    r1, d1 = rover_servi("RELAIS1")
    verifie(d2.startswith(b"ICY 200 OK"), "caster : rover de A servi par le relais NTRIP 2 (%r)" % d2[:40])
    verifie(d1.startswith(b"ICY 200 OK"), "caster : rover de A servi par le relais NTRIP 1 (%r)" % d1[:40])
    trame = S.trame(1005, 19, 7)
    src.sendall(trame)
    verifie(recoit(r2, trame), "caster : trame de B reçue par le rover de A (NTRIP 2, chunked)")
    verifie(recoit(r1, trame), "caster : trame de B reçue par le rover de A (NTRIP 1)")
    j = S.journal(travail)
    verifie("relay RELAIS2: streaming from 127.0.0.1:%d/BASE1 (NTRIP 2" % PORT_B in j, "caster : relais NTRIP 2")
    verifie("relay RELAIS1: streaming from 127.0.0.1:%d/BASE1 (NTRIP 1)" % PORT_B in j, "caster : relais NTRIP 1")
    # B exige un compte : les identifiants du fichier sont envoyés (le mauvais mot de passe, plus
    # bas, est refusé).
    verifie(MDP_RELAIS not in S.journal(tb) + S.journal(tb, "access.log"), "caster : B : mot de passe absent")
    # Mauvais mot de passe : 401, attentes 1, 2, 4, 4.
    verifie(S.attendre_journal(travail, "relay FAUX: upstream refused /BASE1, status 401", 10),
            "caster : mauvais mot de passe : 401 lu")
    verifie(S.attendre_journal_n(travail, "relay FAUX: next attempt in", 4, 15),
            "caster : mauvais mot de passe : nouveaux essais")
    a = attentes(travail, "FAUX")
    verifie(a[:4] == [1, 2, 4, 4], "caster : attentes croissantes plafonnées (%r)" % a)
    # Source de B coupée : B coupe les relais, A coupe ses rovers puis réessaie.
    src.close()
    verifie(coupe(r2), "caster : source amont partie : rover de A coupé (NTRIP 2)")
    verifie(coupe(r1), "caster : source amont partie : rover de A coupé (NTRIP 1)")
    verifie(S.attendre_journal(travail, "relay RELAIS2: upstream closed the connection")
            or S.attendre_journal(travail, "relay RELAIS2: end of stream"), "caster : fin de l'amont lue")
    n = len(attentes(travail, "RELAIS2"))
    verifie(S.attendre_journal_n(travail, "relay RELAIS2: next attempt in", n + 1, 10),
            "caster : nouvel essai après la coupure")
    r0, d = rover1("RELAIS2")
    r0.close()
    verifie(not d.startswith(b"ICY 200"), "caster : pas de base locale sans amont (%r)" % d[:30])
    # La source revient : le relais reprend.
    src = S.cnx(PORT_B)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    S.lire(src, 3, jusqua=b"\r\n\r\n")
    r2, d2 = rover_servi("RELAIS2")
    verifie(d2.startswith(b"ICY 200 OK"), "caster : reprise après le retour de la source")
    src.sendall(trame)
    verifie(recoit(r2, trame), "caster : reprise : trame reçue")
    for k in (r1, r2, src):
        k.close()


def instance_caster(binaire, lanceur):
    tb = tempfile.mkdtemp(prefix="caster-amont-b-")
    procb = None
    try:
        procb = S.lancer(binaire, [], tb, [
            ("caster.yaml", CONFIG_B), ("sourcetable.dat", STR % "BASE1"),
            ("source.auth", "BASE1:base1:mdp-essai-un\n"),
            ("rover.auth", "user:alice:%s:-1:*\n" % S.H_ALICE)], PORT_B)
        verifie(procb.poll() is None, "caster : démarrage de B")
        scenarios_caster.travail_b = tb
        rel = (relais("RELAIS2", "BASE1", PORT_B, 2, silence=60) + relais("RELAIS1", "BASE1", PORT_B, 1, silence=60)
               + relais("FAUX", "BASE1", PORT_B, 2, "faux.id"))
        fichiers = [("caster.yaml", CONFIG_A % (PORT_A, "relay:\n" + rel)), ("source.auth", AUTH_A),
                    ("sourcetable.dat", STR % "RELAIS1" + STR % "RELAIS2")]
        # Fichiers d'identifiants 0600 écrits avant le lancement (S.lancer écrit en 0644).
        orig = S.lancer

        def lancer(binaire_, lanceur_, travail, fichiers_, port, limite_fd=None, env=None):
            ecrire_id(travail, "relais.id", "alice:%s\n" % MDP_RELAIS)
            ecrire_id(travail, "faux.id", "alice:%s" % S_FAUX_MDP, 0o400)
            return orig(binaire_, lanceur_, travail, fichiers_, port, limite_fd, env)
        S.lancer = lancer
        try:
            S.executer(binaire, lanceur, "relais-caster", fichiers, PORT_A, scenarios_caster, SECRETS)
        finally:
            S.lancer = orig
    finally:
        if procb is not None:
            if procb.poll() is None:
                procb.send_signal(signal.SIGTERM)
            try:
                procb.wait(30)
            except subprocess.TimeoutExpired:
                procb.kill()
                procb.wait()
            procb.sortie.close()
        shutil.rmtree(tb, ignore_errors=True)


# ---------------------------------------------------------------------------------------------
# Instance « relais-faux » : faux caster amont, événements et métriques.

# Historique des connexions (historique-gelf.md § 1) : un seul fichier, jamais renommé.
HISTORIQUE = "history_csv: connexions.csv\nhistory_retention_days: 0\n"


def config_faux(rel):
    return CONFIG_A % (PORT_A, EVENEMENTS + HISTORIQUE + "relay:\n" + rel)


def lignes_historique(travail):
    """Lignes de l'historique CSV (dictionnaires par colonne)."""
    import csv
    p = os.path.join(travail, "connexions.csv")
    if not os.path.exists(p):
        return []
    with open(p, newline="") as f:
        return list(csv.DictReader(f))


def ligne_relais(travail, montage, connexion, delai=10):
    """Lignes de l'historique de la base `montage` servie par la connexion `connexion` (pas celles
    de ses rovers), attendues jusqu'à la première ; liste vide si aucune. Une seule est permise."""
    fin = time.monotonic() + delai * S.LENT
    while True:
        l = [x for x in lignes_historique(travail) if x.get("montage") == montage and x.get("role") != "rover"
             and x.get("connexion") == str(connexion)]
        if l or time.monotonic() >= fin:
            return l
        time.sleep(0.1)


GGA = "    gga_latitude: 48.85\n    gga_longitude: 2.35\n    gga_altitude: 35\n    gga_period: 1\n"


def rel_faux():
    return (relais("LCHUNK", "CHUNK", PORT_FAUX, 2, autre=GGA) + relais("LICY", "ICY", PORT_FAUX, 1)
            + relais("LMUET", "MUET", PORT_FAUX) + relais("LREFUS", "REFUS", PORT_FAUX)
            + relais("LABSENT", "ABSENT", PORT_FAUX) + relais("LTABLE", "TABLE", PORT_FAUX)
            + relais("LRTCM2", "RTCM2", PORT_FAUX, 1, silence=60))


def rel_faux2():
    return (relais("LCHUNK", "CHUNK", PORT_FAUX, 2, autre=GGA) + relais("LAJOUT", "AJOUT", PORT_FAUX)
            + relais("LMUET", "MUET", PORT_FAUX) + relais("LREFUS", "REFUS", PORT_FAUX)
            + relais("LABSENT", "ABSENT", PORT_FAUX) + relais("LTABLE", "TABLE", PORT_FAUX)
            + relais("BASE1", "PRIS", PORT_FAUX))


def preparer_faux(travail):
    EV.fichiers_base(travail, config_faux(rel_faux()))
    S.ecrire(travail, "source.auth", AUTH_A)
    S.ecrire(travail, "sourcetable.dat", "".join(STR % m for m in ("LCHUNK", "LICY", "LMUET", "LAJOUT", "BASE1")))
    ecrire_id(travail, "relais.id", "relais:%s\n" % S_AMONT)
    jouer_faux.ecouteur = EV.Ecouteur(os.path.join(travail, "evt", "prise"))
    jouer_faux.faux = Faux()


def jouer_faux(travail, proc):
    E = jouer_faux.ecouteur
    F = jouer_faux.faux
    try:
        jouer_faux_suite(travail, proc, E, F)
    finally:
        F.arreter()
        E.arreter()
        date, _, kq = EV.cles(travail)
        EV.verifier_messages("relais-faux", E.tous(), {date: kq})
        tout = b"".join(E.tous()).decode("latin-1")
        for s in SECRETS:
            verifie(s not in tout, "faux : « %s » absent des événements" % s)
        # Historique CSV : aucun secret, et une seule ligne « relais » par connexion.
        p = os.path.join(travail, "connexions.csv")
        csv_brut = open(p, errors="replace").read() if os.path.exists(p) else ""
        verifie(csv_brut != "", "faux : historique écrit")
        for s in SECRETS:
            verifie(s not in csv_brut, "faux : « %s » absent de l'historique" % s)
        ids = [x["connexion"] for x in lignes_historique(travail) if x["role"] == "relais"]
        verifie(ids != [] and len(ids) == len(set(ids)),
                "faux : historique : une seule ligne « relais » par connexion (%r)" % sorted(ids))


def jouer_faux_suite(travail, proc, E, F):
    # Requête NTRIP 2 exacte, identifiants du fichier, jeton anti-boucle.
    verifie(F.attendre("CHUNK"), "faux : requête NTRIP 2 reçue")
    q = F.de("CHUNK")[0] if F.de("CHUNK") else {"ligne": "", "entetes": {}, "brut": b"", "apres": b""}
    e = q["entetes"]
    verifie(q["ligne"] == "GET /CHUNK HTTP/1.1", "faux : ligne NTRIP 2 (%r)" % q["ligne"])
    verifie(e.get("host") == "127.0.0.1:%d" % PORT_FAUX, "faux : Host (%r)" % e.get("host"))
    verifie(e.get("ntrip-version") == "Ntrip/2.0", "faux : Ntrip-Version")
    verifie(e.get("authorization") == "Basic " + S.b64("relais", S_AMONT), "faux : Authorization du fichier")
    jeton = e.get("x-caster-relais", "")
    verifie(re.fullmatch(r"[0-9a-f]{32}", jeton) is not None, "faux : jeton anti-boucle (%r)" % jeton)
    verifie(jeton not in S.journal(travail), "faux : jeton absent des journaux")
    verifie(F.attendre("ICY") and F.de("ICY")[0]["ligne"] == "GET /ICY HTTP/1.0"
            and "ntrip-version" not in F.de("ICY")[0]["entetes"], "faux : requête NTRIP 1")
    # Flux chunked et ICY relayés aux rovers ; GGA envoyées à l'amont (première tout de suite,
    # puis toutes les gga_period s), jamais à un amont sans position réglée.
    rc, dc = rover_servi("LCHUNK")
    ri, di = rover_servi("LICY")
    verifie(dc.startswith(b"ICY 200 OK") and recoit(rc, FLUX), "faux : flux chunked relayé (décodé)")
    verifie(di.startswith(b"ICY 200 OK") and recoit(ri, FLUX), "faux : flux ICY relayé")
    time.sleep(2.5)
    g = bytes(F.de("CHUNK")[-1]["apres"]).decode("latin-1")
    ggas = re.findall(r"\$GPGGA,\d{6}\.00,4851\.00000,N,00221\.00000,E,1,12,1\.0,35\.0,M,0\.0,M,,\*[0-9A-F]{2}\r\n", g)
    verifie(len(ggas) >= 2, "faux : GGA envoyées à l'amont (%d : %r)" % (len(ggas), g[:200]))
    verifie(len(F.de("ICY")[-1]["apres"]) == 0, "faux : aucune GGA sans position réglée")
    e = E.attendre(lambda x: x.get("type") == "source.up" and x.get("reason_code") == "relais_connecte"
                   and x.get("montage") == "LCHUNK")
    verifie(e is not None and e.get("chunked") is True and e.get("protocole") == "ntrip2" and "compte" not in e,
            "faux : source.up relais_connecte (%r)" % e)
    # Refus : 401, 404, sourcetable ; attentes croissantes plafonnées.
    for local, motif in (("LREFUS", "upstream refused /REFUS, status 401"),
                         ("LABSENT", "upstream refused /ABSENT, status 404"),
                         ("LTABLE", "/TABLE unknown upstream (sourcetable returned)")):
        verifie(S.attendre_journal(travail, "relay %s: %s" % (local, motif), 10), "faux : %s : %s" % (local, motif))
        r0, d = rover1(local)
        r0.close()
        verifie(not d.startswith(b"ICY 200"), "faux : %s : pas de base locale" % local)
    verifie(S.attendre_journal_n(travail, "relay LREFUS: next attempt in", 4, 15), "faux : 401 : nouveaux essais")
    a = attentes(travail, "LREFUS")
    verifie(a[:4] == [1, 2, 4, 4], "faux : attentes 1, 2, 4, 4 (%r)" % a)
    # NTRIP 1 sans en-têtes, flux RTCM 2 : base créée, aucun octet perdu (ceux lus en cherchant
    # un en-tête sont relayés en tête du flux).
    verifie(S.attendre_journal(travail, "relay LRTCM2: streaming from 127.0.0.1:%d/RTCM2 (NTRIP 1)" % PORT_FAUX),
            "faux : ICY sans en-têtes, RTCM 2 : flux reconnu")
    m = re.search(r'caster_rtcm_bytes_total\{mountpoint="LRTCM2"\} (\d+)', page_metriques())
    verifie(m is not None and int(m.group(1)) == len(RTCM2),
            "faux : RTCM 2 : %d octets relayés (%r)" % (len(RTCM2), m and m.group(0)))
    # /net : received_bytes d'un relais = tout ce qui est reçu de l'amont, statut et en-têtes de
    # la réponse compris (admin-api.md § 5, « requête comprise », comme une source locale).
    attendu = len(b"ICY 200 OK\r\n" + RTCM2)
    vus = []
    fin = time.monotonic() + 10 * S.LENT
    while time.monotonic() < fin:
        d, _ = S.requete("GET /adm/api/v1/net?user=surveillant&password=mdp-essai-admin-relais HTTP/1.1\r\n"
                         "Host: x\r\n\r\n", port=PORT_A)
        try:
            net = json.loads(d.partition(b"\r\n\r\n")[2])
        except ValueError:
            net = {}
        n = [v.get("received_bytes") for v in net.values() if v.get("mountpoint") == "LRTCM2"]
        vus += n
        if any(x >= len(RTCM2) for x in n):
            break
        time.sleep(0.1)
    complets = [x for x in vus if x >= len(RTCM2)]
    verifie(complets != [] and all(x == attendu for x in complets),
            "faux : /net : relais LRTCM2 : received_bytes = %d, réponse de l'amont comprise (%r)" % (attendu, vus[-5:]))
    # Refus de l'amont : événement relais.refus (statut, échecs de suite) et métrique.
    for local, raison, statut in (("LREFUS", "statut_refuse", 401), ("LABSENT", "statut_refuse", 404),
                                  ("LTABLE", "montage_inconnu", None)):
        e = E.attendre(lambda x: x.get("type") == "relais.refus" and x.get("montage") == local)
        verifie(e is not None and e.get("reason_code") == raison and e.get("statut") == statut
                and e.get("echecs") == 1 and "compte" not in e, "faux : relais.refus %s (%r)" % (local, e))
    e = E.attendre(lambda x: x.get("type") == "relais.refus" and x.get("montage") == "LREFUS" and x.get("echecs") == 3)
    verifie(e is not None, "faux : relais.refus : échecs de suite comptés (%r)" % e)
    p = page_metriques()
    m = re.search(r'caster_relay_refusals_total\{reason="statut_refuse"\} (\d+)', p)
    verifie(m is not None and int(m.group(1)) >= 6, "faux : métriques : refus de l'amont comptés (%r)" % (m and m.group(0)))
    m = re.search(r'caster_relay_refusals_total\{reason="montage_inconnu"\} (\d+)', p)
    verifie(m is not None and int(m.group(1)) >= 1, "faux : métriques : sourcetable rendue comptée")
    # Amont muet : rover coupé après silence_timeout, nouvel essai.
    rm, dm = rover_servi("LMUET")
    verifie(dm.startswith(b"ICY 200 OK"), "faux : amont muet : base locale créée")
    verifie(coupe(rm, 2 * S.LENT + 5), "faux : amont muet : rover coupé")
    verifie(S.attendre_journal(travail, "relay LMUET: upstream silent for %d s" % (2 * S.LENT)), "faux : silence lu")
    verifie(F.attendre("MUET", 2, 10), "faux : amont muet : nouvel essai")
    e = E.attendre(lambda x: x.get("type") == "source.down" and x.get("montage") == "LMUET")
    verifie(e is not None and e.get("reason_code") == "delai_lecture", "faux : source.down delai_lecture (%r)" % e)
    # Historique CSV : la base servie par le relais a sa ligne, marquée « relais » (pas
    # « source »), mêmes colonnes ; connexion, octets et raison égaux à ceux de source.down.
    hs = ligne_relais(travail, "LMUET", e and e.get("connexion"))
    verifie(len(hs) == 1, "faux : historique : exactement une ligne pour la connexion de LMUET (%d)" % len(hs))
    h = hs[0] if len(hs) == 1 else None
    verifie(h is not None and h["role"] == "relais" and h["base_servie"] == "MUET" and h["utilisateur"] == ""
            and h["adresse_ip"] == "127.0.0.1" and h["reason_code"] == "delai_lecture" and h["octets_envoyes"] == "0"
            and e is not None and h["connexion"] == str(e.get("connexion"))
            and h["octets_recus"] == str(e.get("octets_recus")),
            "faux : historique : ligne « relais » de LMUET, comme source.down (%r, %r)" % (h, e))
    verifie(all(x["role"] in ("rover", "source", "relais") for x in lignes_historique(travail))
            and not any(x["role"] == "source" and x["montage"].startswith("L") for x in lignes_historique(travail)),
            "faux : historique : aucun relais écrit « source »")
    # Métriques : la base relayée compte comme une source.
    p = page_metriques()
    verifie(re.search(r'caster_connections\{type="source"\} [1-9]', p) is not None,
            "faux : métriques : sources relayées comptées")
    # Rechargement : LICY retiré (rover coupé), LAJOUT ajouté, LCHUNK gardé (même connexion) ;
    # BASE1 ajouté alors qu'une source locale tient ce nom : pas de connexion à l'amont.
    src = S.cnx(PORT_A)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    d, _ = S.lire(src, 3, jusqua=b"\r\n\r\n")
    verifie(d == b"ICY 200 OK\r\n\r\n", "faux : source locale BASE1 (%r)" % d)
    n_chunk = len(F.de("CHUNK"))
    S.ecrire(travail, "caster.yaml", config_faux(rel_faux2()))
    proc.send_signal(signal.SIGHUP)
    verifie(S.attendre_journal(travail, "relay LICY: removed or changed by the configuration"),
            "faux : rechargement : relais retiré")
    verifie(coupe(ri), "faux : rechargement : rover du relais retiré coupé")
    verifie(F.attendre("AJOUT"), "faux : rechargement : relais ajouté essayé")
    ra, da = rover_servi("LAJOUT")
    verifie(da.startswith(b"ICY 200 OK") and recoit(ra, FLUX), "faux : rechargement : relais ajouté servi")
    verifie(recoit(rc, FLUX * 2, 2) or recoit(rc, FLUX, 2), "faux : rechargement : relais gardé toujours servi")
    verifie(len(F.de("CHUNK")) == n_chunk, "faux : rechargement : relais gardé sans reconnexion")
    verifie(S.attendre_journal_n(travail, "relay BASE1: local mountpoint already in use, not connecting", 2, 10),
            "faux : nom local pris par une source : pas de connexion, nouvel essai plus tard")
    verifie(F.de("PRIS") == [], "faux : nom local pris : l'amont n'a rien reçu")
    src.close()
    verifie(F.attendre("PRIS", 1, 15), "faux : nom local libéré : relais essayé")
    e = E.attendre(lambda x: x.get("type") == "source.down" and x.get("montage") == "LICY")
    verifie(e is not None and e.get("reason_code") == "relais_retire", "faux : source.down relais_retire (%r)" % e)
    hs = ligne_relais(travail, "LICY", e and e.get("connexion"))
    verifie(len(hs) == 1, "faux : historique : exactement une ligne pour la connexion de LICY (%d)" % len(hs))
    h = hs[0] if len(hs) == 1 else None
    verifie(h is not None and h["role"] == "relais" and h["base_servie"] == "ICY" and h["reason_code"] == "relais_retire"
            and e is not None and h["connexion"] == str(e.get("connexion")) and int(h["octets_recus"]) > 0
            and h["octets_recus"] == str(e.get("octets_recus")),
            "faux : historique : ligne « relais » de LICY retiré (%r)" % (h,))
    # Le rover de LICY a aussi sa ligne : point de montage local, base servie LICY.
    rv = [x for x in lignes_historique(travail) if x["role"] == "rover" and x["montage"] == "LICY"]
    verifie(rv != [] and rv[-1]["base_servie"] == "LICY", "faux : historique : rover du relais (%r)" % rv[-1:])
    p = page_metriques()
    verifie(re.search(r'caster_disconnects_total\{[^}]*reason="relais_retire"[^}]*\} 1', p) is not None
            or 'reason="relais_retire"' in p, "faux : métriques : relais_retire")
    # Identifiants changés : le relais repart avec les nouveaux ; fichier devenu illisible
    # (droits trop larges) : anciens gardés, rien n'est coupé.
    ecrire_id(travail, "relais.id", "relais:%s\n" % S_NOUVEAU, 0o644)
    proc.send_signal(signal.SIGHUP)
    verifie(S.attendre_journal(travail, "relay LCHUNK: previous credentials kept"),
            "faux : identifiants illisibles : anciens gardés")
    verifie(recoit(rc, FLUX, 3), "faux : identifiants illisibles : relais toujours servi")
    os.chmod(os.path.join(travail, "relais.id"), 0o600)
    n_chunk = len(F.de("CHUNK"))
    proc.send_signal(signal.SIGHUP)
    verifie(F.attendre("CHUNK", n_chunk + 1), "faux : nouveaux identifiants : relais repris")
    q = F.de("CHUNK")[-1]
    verifie(q["entetes"].get("authorization") == "Basic " + S.b64("relais", S_NOUVEAU),
            "faux : nouveaux identifiants envoyés")
    verifie(coupe(rc), "faux : identifiants changés : rovers de l'ancien relais coupés")
    for k in (rc, ri, ra, rm):
        k.close()


def instance_faux(binaire, lanceur):
    EV.instance(binaire, lanceur, "relais-faux", preparer_faux, jouer_faux, secrets=SECRETS)


# ---------------------------------------------------------------------------------------------
# Instance « relais-boucle » : relais vers soi-même.

def scenarios_boucle(travail, proc):
    verifie(S.attendre_journal(travail, "relay loop: request from this caster refused", 10),
            "boucle : requête venue de ce caster refusée")
    verifie(S.attendre_journal(travail, "relay SOI: upstream refused /BASE1, status 404", 10),
            "boucle : le relais lit le refus")
    r0, d = rover1("SOI")
    r0.close()
    verifie(not d.startswith(b"ICY 200"), "boucle : pas de base locale")
    # Un rover qui porte un autre jeton est servi comme les autres.
    src = S.cnx(PORT_A)
    src.sendall(b"SOURCE mdp-essai-un /BASE1\r\nSource-Agent: NTRIP essai\r\n\r\n")
    S.lire(src, 3, jusqua=b"\r\n\r\n")
    r = S.cnx(PORT_A)
    r.sendall(b"GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\nX-Caster-Relais: " + b"0" * 32 + b"\r\n\r\n")
    d, _ = S.lire(r, 3, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"ICY 200 OK"), "boucle : jeton étranger : rover servi (%r)" % d[:30])
    for k in (r, src):
        k.close()


def check(binaire, nom, yaml, fichiers_id, attendu_ok, motif):
    t = tempfile.mkdtemp(prefix="caster-amont-check-")
    try:
        for n, texte in (("caster.yaml", yaml), ("source.auth", AUTH_A), ("sourcetable.dat", STR % "BASE1")):
            with open(os.path.join(t, n), "w") as f:
                f.write(texte)
        for n, texte, mode in fichiers_id:
            ecrire_id(t, n, texte, mode)
        p = subprocess.run([binaire, "-c", os.path.join(t, "caster.yaml"), "--check"], cwd=t,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        sortie = p.stdout.decode("utf-8", "replace")
        verifie((p.returncode == 0) == attendu_ok, "%s : --check, code %d" % (nom, p.returncode))
        verifie(motif in sortie, "%s : message « %s » (%r)" % (nom, motif, sortie[-300:]))
        for s in SECRETS:
            verifie(s not in sortie, "%s : « %s » absent" % (nom, s))
    finally:
        shutil.rmtree(t, ignore_errors=True)


def checks(binaire):
    boucle = CONFIG_A % (PORT_A, "relay:\n  - host: 127.0.0.1\n    port: %d\n    mountpoint: BASE1\n"
                         "    local_mountpoint: SOI\n" % PORT_A)
    check(binaire, "check boucle", boucle, [], False, "boucle refusée")
    lisible = CONFIG_A % (PORT_A, "relay:\n" + relais("L", "M", PORT_FAUX))
    check(binaire, "check droits", lisible, [("relais.id", "relais:%s\n" % S_AMONT, 0o644)], False, "relais.id")
    check(binaire, "check absent", lisible, [], False, "relais.id")
    check(binaire, "check bon", lisible, [("relais.id", "relais:%s\n" % S_AMONT, 0o600)], True, "")


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        S.LENT = 8
    checks(binaire)
    instance_caster(binaire, lanceur)
    instance_faux(binaire, lanceur)
    boucle = CONFIG_A % (PORT_A, "relay:\n  - host: vbs-lent.essai\n    port: %d\n    mountpoint: BASE1\n"
                         "    local_mountpoint: SOI\n    retry_delay_min: 1\n    retry_delay_max: 2\n" % PORT_A)
    S.avec_resolveur(binaire, "relais-boucle", {"CASTER_ESSAI_RESOLUTION_S": "1"},
                     lambda: S.executer(binaire, lanceur, "relais-boucle",
                                        [("caster.yaml", boucle), ("source.auth", AUTH_A),
                                         ("sourcetable.dat", STR % "BASE1")], PORT_A, scenarios_boucle, SECRETS))
    print("relais amont : %d vérification(s), %d échec(s)" % (S.nb, len(S.echecs)))
    sys.exit(1 if S.echecs else 0)


if __name__ == "__main__":
    principal()
