#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais de caster-nats (docs/extensions/caster-nats.md) avec un vrai serveur NATS local.

    python3 -I tests/caster_nats.py CASTER-NATS CASTER [LANCEUR…]   (LANCEUR : valgrind…, pour
                                                                     caster-nats seulement)

nats-server (paquet Ubuntu) écoute sur 127.0.0.1 seulement, en TLS seulement, avec un compte ;
certificats, clés et mot de passe d'essai sont faits à chaque lancement (factices, dans un
dossier temporaire). Un abonné NATS minimal (protocole texte, TLS) reçoit les messages.
Scénarios : configurations refusées ; serveur NATS absent au démarrage (rien ne bloque, les
événements attendent puis partent) ; événements du vrai caster publiés octet pour octet
(preuve juste) sur caster.<nom>.<type> ; messages refusés (JSON, nom, type, taille) ; file
bornée (les plus anciens jetés, comptés) ; serveur arrêté puis relancé ; mauvaise autorité de
certification (jamais connecté) ; serveur gelé pendant la poignée TLS (arrêt rapide) ;
arrêt propre (code 0, prise retirée). Ports :
CASTER_ESSAI_PORT + 7 (NATS) et + 9 (caster). Bibliothèque standard seulement.
"""
import hashlib
import hmac
import json
import re
import os
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time

PORT = int(os.environ.get("CASTER_ESSAI_PORT", "24200"))
PORT_NATS = PORT + 7
PORT_CASTER = PORT + 9
LENT = 1
MDP = "mdp-nats-essai-factice-8Rw3"

echecs = []
nb = 0


def verifie(cond, texte):
    global nb
    nb += 1
    if not cond:
        echecs.append(texte)
        print("ÉCHEC :", texte, flush=True)


def ecrire(chemin, texte, mode=0o600):
    with open(chemin, "w") as f:
        f.write(texte)
    os.chmod(chemin, mode)


def certificats(d):
    """Autorité, certificat du serveur (127.0.0.1), et une autre autorité qui ne l'a pas signé."""
    def o(*a):
        subprocess.run(["openssl"] + list(a), cwd=d, check=True, capture_output=True)
    for ca in ("ca", "autre-ca"):
        o("req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-keyout",
          ca + ".key", "-out", ca + ".pem", "-days", "2", "-subj", "/CN=essai-" + ca,
          "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign,cRLSign")
    o("req", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-keyout", "srv.key", "-out",
      "srv.csr", "-subj", "/CN=127.0.0.1")
    ecrire(os.path.join(d, "ext"), "subjectAltName=IP:127.0.0.1\nkeyUsage=critical,digitalSignature\n"
           "extendedKeyUsage=serverAuth\nsubjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid\n")
    o("x509", "-req", "-in", "srv.csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-out", "srv.pem",
      "-days", "2", "-extfile", "ext")
    # Même clé, certifiée par l'autre autorité (celle qu'on fait passer pour une autorité « du système »).
    o("x509", "-req", "-in", "srv.csr", "-CA", "autre-ca.pem", "-CAkey", "autre-ca.key", "-CAcreateserial", "-out",
      "srv-autre.pem", "-days", "2", "-extfile", "ext")


class Serveur:
    def __init__(self, d, cert="srv.pem"):
        self.d = d
        self.proc = None
        ecrire(os.path.join(d, "nats.conf"),
               "listen: 127.0.0.1:%d\ntls { cert_file: %s, key_file: srv.key, timeout: 2 }\n"
               "authorization { user: essai, password: \"%s\" }\nmax_payload: 4096\n" % (PORT_NATS, cert, MDP))

    def demarrer(self):
        self.journal = open(os.path.join(self.d, "nats-server.log"), "ab")
        self.proc = subprocess.Popen(["nats-server", "-c", "nats.conf"], cwd=self.d, stdout=self.journal,
                                     stderr=subprocess.STDOUT)
        fin = time.monotonic() + 10
        while time.monotonic() < fin:
            try:
                socket.create_connection(("127.0.0.1", PORT_NATS), timeout=0.2).close()
                return
            except OSError:
                time.sleep(0.05)
        verifie(False, "nats-server démarré")

    def arreter(self):
        if self.proc is not None:
            self.proc.terminate()
            self.proc.wait(10)
            self.proc = None
            self.journal.close()


class Abonne:
    """Abonné NATS minimal : TLS (après l'INFO du serveur), CONNECT, SUB caster.>, lecture des MSG."""

    def __init__(self, d):
        s = socket.create_connection(("127.0.0.1", PORT_NATS), timeout=5)
        f = s.makefile("rb")
        verifie(f.readline().startswith(b"INFO "), "abonné : INFO du serveur")
        ctx = ssl.create_default_context(cafile=os.path.join(d, "ca.pem"))
        self.s = ctx.wrap_socket(s, server_hostname="127.0.0.1")
        self.s.sendall(("CONNECT %s\r\nSUB caster.> 1\r\nPING\r\n" % json.dumps(
            {"verbose": False, "pedantic": False, "user": "essai", "pass": MDP, "tls_required": True,
             "name": "abonne-essai", "lang": "python", "version": "0"})).encode())
        self.f = self.s.makefile("rb")
        self.recus = []
        self.ferme = False
        self.verrou = threading.Lock()
        ligne = self.f.readline()
        verifie(ligne == b"PONG\r\n", "abonné : connecté (%r)" % ligne)
        # Plus de délai une fois connecté : un abonné sans message pendant un moment (valgrind
        # lent au démarrage) ne doit pas s'arrêter de lire.
        self.s.settimeout(None)
        threading.Thread(target=self.lire, daemon=True).start()

    def lire(self):
        try:
            while True:
                ligne = self.f.readline()
                if not ligne:
                    return
                if ligne.startswith(b"PING"):
                    self.s.sendall(b"PONG\r\n")
                elif ligne.startswith(b"MSG "):
                    mots = ligne.split()
                    n = int(mots[-1])
                    corps = self.f.read(n + 2)[:n]
                    with self.verrou:
                        self.recus.append((mots[1].decode(), corps))
        except (OSError, ValueError):
            pass
        finally:
            self.ferme = True

    def tous(self):
        with self.verrou:
            return list(self.recus)

    def attendre(self, pred, delai=5.0):
        fin = time.monotonic() + delai * LENT
        while time.monotonic() < fin:
            for sujet, corps in self.tous():
                if pred(sujet, corps):
                    return sujet, corps
            time.sleep(0.05)
        return None

    def fermer(self):
        try:
            self.s.close()
        except OSError:
            pass


def config_relais(d, extra="", ca="ca.pem", url=None, nom="essai"):
    ecrire(os.path.join(d, "nats.auth"), "essai:%s\n" % MDP)
    ecrire(os.path.join(d, "caster-nats.yaml"),
           "socket: evt/prise\nname: %s\nurl: %s\nca_file: %s\ncredentials_file: nats.auth\n%s"
           % (nom, url or "tls://127.0.0.1:%d" % PORT_NATS, ca, extra))


class Relais:
    def __init__(self, binaire, lanceur, d, env=None):
        self.sortie = open(os.path.join(d, "relais.txt"), "wb")
        self.proc = subprocess.Popen(lanceur + [binaire, "-c", os.path.join(d, "caster-nats.yaml")], cwd=d,
                                     stdout=self.sortie, stderr=subprocess.STDOUT,
                                     env=dict(os.environ, **(env or {})))
        self.d = d
        fin = time.monotonic() + 20 * LENT
        while time.monotonic() < fin and not os.path.exists(os.path.join(d, "evt", "prise")):
            if self.proc.poll() is not None:
                break
            time.sleep(0.05)
        verifie(os.path.exists(os.path.join(d, "evt", "prise")), "caster-nats : prise ouverte")
        if os.path.exists(os.path.join(d, "evt", "prise")):
            verifie(os.stat(os.path.join(d, "evt", "prise")).st_mode & 0o777 == 0o600, "caster-nats : prise en 0600")

    def journal(self):
        return open(os.path.join(self.d, "relais.txt"), errors="replace").read()

    def attendre_journal(self, motif, delai=10):
        fin = time.monotonic() + delai * LENT
        while time.monotonic() < fin:
            if motif in self.journal():
                return True
            time.sleep(0.05)
        return False

    def arreter(self, duree=None):
        t0 = time.monotonic()
        self.proc.send_signal(signal.SIGTERM)
        if duree is not None:
            try:
                self.proc.wait(duree)
            except subprocess.TimeoutExpired:
                pass
            self.duree = time.monotonic() - t0
        try:
            code = self.proc.wait(30 * LENT)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            code = self.proc.wait()
        self.sortie.close()
        return code


def faux_caster(d, delai=10):
    """Client de la prise, comme le caster (même utilisateur). Le fichier de la prise existe dès
    bind() mais la prise refuse jusqu'à listen() : sous valgrind cet écart peut durer, d'où
    les nouveaux essais (ECONNREFUSED seulement) jusqu'au délai."""
    fin = time.monotonic() + delai * LENT
    while True:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        try:
            s.connect(os.path.join(d, "evt", "prise"))
            return s
        except ConnectionRefusedError:
            s.close()
            if time.monotonic() >= fin:
                raise
            time.sleep(0.05)


def evt(t, seq, nom="essai"):
    return json.dumps({"v": 1, "type": t, "caster": nom, "seq": seq}, separators=(",", ":")).encode()


def dossier():
    d = tempfile.mkdtemp(prefix="cnats-", dir="/tmp")
    os.mkdir(os.path.join(d, "evt"), 0o700)
    certificats(d)
    return d


def essai_configurations(binaire, lanceur):
    d = dossier()
    try:
        def check(texte):
            r = subprocess.run(lanceur + [binaire, "-c", os.path.join(d, "caster-nats.yaml"), "--check"], cwd=d,
                               capture_output=True, text=True, timeout=120)
            verifie(MDP not in r.stdout + r.stderr, "configurations : mot de passe jamais écrit (%s)" % texte)
            return r.returncode, r.stdout + r.stderr
        config_relais(d)
        code, s = check("valide")
        verifie(code == 0 and "configuration valide" in s, "configurations : valide (%r)" % s)
        config_relais(d, url="nats://127.0.0.1:%d" % PORT_NATS)
        code, s = check("en clair")
        verifie(code == 1 and "TLS seulement" in s, "configurations : nats:// refusé (TLS seulement)")
        config_relais(d, url="tls://essai:%s@127.0.0.1:%d" % (MDP, PORT_NATS))
        code, s = check("identifiants dans l'adresse")
        verifie(code == 1, "configurations : identifiants dans l'adresse refusés")
        config_relais(d, "port_inconnu: 1\n")
        code, s = check("clé inconnue")
        verifie(code == 1 and "clé inconnue" in s, "configurations : clé inconnue refusée")
        config_relais(d, "queue_max: 0\n")
        code, s = check("queue_max")
        verifie(code == 1, "configurations : queue_max 0 refusé")
        config_relais(d)
        os.chmod(os.path.join(d, "nats.auth"), 0o644)
        code, s = check("identifiants 0644")
        verifie(code == 1 and "0600" in s, "configurations : identifiants lisibles par d'autres refusés")
        config_relais(d)
        os.chmod(os.path.join(d, "evt"), 0o755)
        p = subprocess.run(lanceur + [binaire, "-c", os.path.join(d, "caster-nats.yaml")], cwd=d,
                           capture_output=True, text=True, timeout=120)
        verifie(p.returncode == 1 and "mode 0700" in p.stderr, "configurations : dossier de la prise en 0755 refusé")
    finally:
        shutil.rmtree(d, ignore_errors=True)


CASTER_YAML = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
events_socket: evt/prise
events_key_file: cles
events_name: essai
""" % PORT_CASTER


def essai_bout_en_bout(binaire, lanceur, caster):
    """Serveur NATS absent au départ ; vrai caster ; puis serveur arrêté et relancé."""
    d = dossier()
    serveur = Serveur(d)
    relais = None
    proc = None
    abonne = None
    try:
        config_relais(d)
        relais = Relais(binaire, lanceur, d)
        verifie(relais.attendre_journal("NATS not reachable yet"), "bout en bout : NATS absent dit, sans blocage")
        ecrire(os.path.join(d, "caster.yaml"), CASTER_YAML, 0o644)
        ecrire(os.path.join(d, "sourcetable.dat"), "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n")
        ecrire(os.path.join(d, "source.auth"), "BASE1:base1:mdp-essai-un\n")
        proc = subprocess.Popen([caster, "-c", os.path.join(d, "caster.yaml")], cwd=d, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
        verifie(relais.attendre_journal("caster connected"), "bout en bout : caster connecté à caster-nats")
        fin = time.monotonic() + 10
        while time.monotonic() < fin:
            try:
                socket.create_connection(("127.0.0.1", PORT_CASTER), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.05)
        s = socket.create_connection(("127.0.0.1", PORT_CASTER), timeout=5)
        s.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
        s.recv(100)
        s.close()
        time.sleep(0.5)
        # Le serveur arrive : les événements en attente partent.
        serveur.demarrer()
        abonne = Abonne(d)
        r = abonne.attendre(lambda su, c: su == "caster.essai.source.down", delai=10)
        verifie(r is not None, "bout en bout : source.down publié après l'arrivée du serveur")
        sujets = [su for su, _ in abonne.tous()]
        verifie(sujets[:3] == ["caster.essai.config.revision", "caster.essai.source.up", "caster.essai.source.down"],
                "bout en bout : ordre gardé, attente comprise (%r)" % sujets)
        t = open(os.path.join(d, "cles")).read().split()
        kq = bytes.fromhex(t[3])
        for su, corps in abonne.tous():
            e = json.loads(corps)
            verifie(su == "caster.essai." + e["type"], "bout en bout : sujet %s" % su)
            preuve = hmac.new(kq, corps[:corps.rindex(b',"preuve":"')], hashlib.sha256).hexdigest()
            verifie(preuve == e["preuve"], "bout en bout : message publié octet pour octet (preuve juste)")
        # Serveur arrêté : le caster et caster-nats continuent ; relancé : les événements partent.
        abonne.fermer()
        serveur.arreter()
        verifie(relais.attendre_journal("NATS disconnected"), "bout en bout : déconnexion dite")
        s = socket.create_connection(("127.0.0.1", PORT_CASTER), timeout=5)
        s.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
        verifie(s.recv(100) == b"ICY 200 OK\r\n\r\n", "bout en bout : le caster sert, NATS arrêté")
        s.close()
        time.sleep(0.5)
        serveur.demarrer()
        abonne = Abonne(d)
        r = abonne.attendre(lambda su, c: su == "caster.essai.source.down", delai=15)
        verifie(r is not None, "bout en bout : événements du temps de l'arrêt publiés après la relance")
        verifie(relais.attendre_journal("NATS reconnected"), "bout en bout : reconnexion dite")
    finally:
        if proc is not None:
            proc.send_signal(signal.SIGTERM)
            proc.wait(30)
        if relais is not None:
            code = relais.arreter()
            verifie(code == 0, "bout en bout : caster-nats arrêté, code %s" % code)
            verifie(not os.path.exists(os.path.join(d, "evt", "prise")), "bout en bout : prise retirée à l'arrêt")
            j = relais.journal()
            verifie(MDP not in j, "bout en bout : mot de passe absent du journal")
            if echecs:
                print("---- caster-nats ----\n" + j)
        if abonne is not None:
            abonne.fermer()
        serveur.arreter()
        shutil.rmtree(d, ignore_errors=True)


def essai_refus_et_file(binaire, lanceur):
    d = dossier()
    serveur = Serveur(d)
    relais = None
    abonne = None
    try:
        config_relais(d, "queue_max: 3\n")
        relais = Relais(binaire, lanceur, d)
        c = faux_caster(d)
        verifie(relais.attendre_journal("caster connected"), "file : faux caster connecté")
        c.send(b"pas du json")
        c.send(b"[1,2]")
        c.send(evt("source.up", 1, nom="autre"))
        c.send(evt("inconnu.type", 2))
        c.send(b"{" + b" " * 3000 + b"}")
        for k in range(10):
            c.send(evt("alerte", 100 + k))
        time.sleep(1 * LENT)
        serveur.demarrer()
        abonne = Abonne(d)
        r = abonne.attendre(lambda su, co: json.loads(co)["seq"] == 109, delai=10)
        verifie(r is not None, "file : dernier message publié")
        time.sleep(0.5)
        seqs = [json.loads(co)["seq"] for _, co in abonne.tous()]
        verifie(seqs == [107, 108, 109], "file : 3 gardés au plus, les plus anciens jetés (%r)" % seqs)
        c.send(evt("rover.connect", 200))
        r = abonne.attendre(lambda su, co: su == "caster.essai.rover.connect")
        verifie(r is not None, "file : publication directe une fois connecté")
        c.close()
    finally:
        if relais is not None:
            code = relais.arreter()
            verifie(code == 0, "file : arrêt, code %s" % code)
            j = relais.journal()
            verifie("received 16, published 4, waiting 0, dropped (queue full) 7, refused: too large 1, not JSON 2, "
                    "other name 1, unknown type 1" in j, "file : bilan exact au journal")
            if echecs:
                print("---- caster-nats ----\n" + j)
        if abonne is not None:
            abonne.fermer()
        serveur.arreter()
        shutil.rmtree(d, ignore_errors=True)


def essai_autre_autorite(binaire, lanceur):
    d = dossier()
    serveur = Serveur(d)
    relais = None
    try:
        serveur.demarrer()
        config_relais(d, ca="autre-ca.pem")
        relais = Relais(binaire, lanceur, d)
        c = faux_caster(d)
        c.send(evt("alerte", 1))
        time.sleep(3 * LENT)
        verifie("NATS connected" not in relais.journal(), "autorité : certificat du serveur refusé, jamais connecté")
        c.close()
        code = relais.arreter()
        verifie(code == 0, "autorité : arrêt, code %s" % code)
        verifie("waiting 1" in relais.journal(), "autorité : le message attend, rien n'a fui en clair")
        # Bonne autorité, mais un nom que le certificat ne porte pas (il ne porte que 127.0.0.1).
        config_relais(d, url="tls://localhost:%d" % PORT_NATS)
        relais = Relais(binaire, lanceur, d)
        time.sleep(3 * LENT)
        verifie("NATS connected" not in relais.journal(), "autorité : nom absent du certificat, jamais connecté")
        # Témoin : même configuration avec l'adresse que porte le certificat : connecté.
        code = relais.arreter()
        verifie(code == 0, "autorité : nom absent du certificat : arrêt, code %s" % code)
        config_relais(d)
        relais = Relais(binaire, lanceur, d)
        verifie(relais.attendre_journal("NATS connected"), "autorité : témoin, adresse du certificat, connecté")
    finally:
        if relais is not None:
            code = relais.arreter()
            verifie(code == 0, "autorité : arrêt, code %s" % code)
        serveur.arreter()
        shutil.rmtree(d, ignore_errors=True)


def gros_evt(seq):
    """Événement d'environ 1,5 Ko (le contenu ne compte pas pour caster-nats)."""
    return json.dumps({"v": 1, "type": "alerte", "caster": "essai", "seq": seq, "remplissage": "x" * 1450},
                      separators=(",", ":")).encode()


def envoyer_sans_attendre(c, messages):
    """Envoie sans bloquer ; rend le nombre d'envois refusés (prise du relais pleine) et le temps."""
    c.setblocking(False)
    pleins = 0
    t0 = time.monotonic()
    for m in messages:
        while True:
            try:
                c.send(m)
                break
            except BlockingIOError:
                pleins += 1
                time.sleep(0.001)
                if time.monotonic() - t0 > 30 * LENT:
                    return pleins, time.monotonic() - t0
    return pleins, time.monotonic() - t0


def essai_nats_gele(binaire, lanceur):
    """Serveur NATS figé (SIGSTOP : ni réponse, ni RST) : la prise reste lue, la file se remplit
    jusqu'à queue_max, SIGCONT la vide ; un arrêt pendant le gel rend la main vite."""
    d = dossier()
    serveur = Serveur(d)
    relais = None
    abonne = None
    try:
        serveur.demarrer()
        abonne = Abonne(d)
        config_relais(d, "queue_max: 500\n")
        relais = Relais(binaire, lanceur, d)
        verifie(relais.attendre_journal("NATS connected"), "gel : connecté")
        c = faux_caster(d)
        verifie(relais.attendre_journal("caster connected"), "gel : faux caster connecté")
        serveur.proc.send_signal(signal.SIGSTOP)
        # 1. Tout de suite après le gel, 13 000 messages de 1,5 Ko (≈ 20 Mo) : bien plus que les
        # tampons du système et de nats.c, l'écriture vers NATS finit par être retenue. La
        # lecture de la prise, elle, ne s'arrête jamais (elle n'appelle pas nats.c).
        pleins, duree = envoyer_sans_attendre(c, [gros_evt(k) for k in range(13000)])
        verifie(duree < 20 * LENT, "gel : 13 000 messages lus en %.1f s, serveur figé (prise jamais bloquée)" % duree)
        # 2. Le serveur figé est vu (délai d'écriture ou pings sans réponse).
        verifie(relais.attendre_journal("NATS disconnected", delai=20), "gel : serveur figé vu comme perdu")
        # 3. Pendant la perte, la file se remplit jusqu'à queue_max, les plus anciens sont jetés.
        pleins, duree = envoyer_sans_attendre(c, [gros_evt(20000 + k) for k in range(3000)])
        verifie(duree < 10 * LENT, "gel : 3 000 messages de plus lus en %.1f s pendant la perte" % duree)
        # 4. SIGCONT : la connexion revient, la file part (le plus récent arrive).
        serveur.proc.send_signal(signal.SIGCONT)
        r = abonne.attendre(lambda su, co: json.loads(co)["seq"] == 22999, delai=40)
        verifie(r is not None, "gel : après SIGCONT, la file part (dernier message reçu)")
        c.close()
        code = relais.arreter()
        verifie(code == 0, "gel : arrêt, code %s" % code)
        j = relais.journal()
        verifie("received 16000," in j, "gel : les 16 000 messages lus")
        m = re.search(r"dropped \(queue full\) (\d+),", j)
        verifie(m is not None and int(m.group(1)) >= 2000,
                "gel : file pleine pendant la perte, au moins 2 000 plus anciens jetés et comptés (%s)"
                % (m.group(1) if m else None))
        verifie("NATS reconnected" in j, "gel : reconnexion dite")
        relais = None
        # Arrêt pendant le gel : la main rendue en VIDAGE_FINAL + 2 × délai d'écriture (3 s) et un peu.
        relais = Relais(binaire, lanceur, d)
        verifie(relais.attendre_journal("NATS connected"), "gel : reconnecté (second relais)")
        c = faux_caster(d)
        relais.attendre_journal("caster connected")
        serveur.proc.send_signal(signal.SIGSTOP)
        envoyer_sans_attendre(c, [gros_evt(10000 + k) for k in range(3000)])
        code = relais.arreter(duree=30 * LENT)
        verifie(code == 0 and relais.duree < 5 * LENT,
                "gel : SIGTERM pendant le gel rend la main en %.1f s (code %s)" % (relais.duree, code))
        relais = None
        c.close()
        serveur.proc.send_signal(signal.SIGCONT)
    finally:
        if relais is not None:
            relais.arreter()
        if abonne is not None:
            abonne.fermer()
        if serveur.proc is not None:
            serveur.proc.send_signal(signal.SIGCONT)
        serveur.arreter()
        if echecs and relais is not None:
            print("---- caster-nats ----\n" + relais.journal())
        shutil.rmtree(d, ignore_errors=True)


def essai_autorite_du_systeme(binaire, lanceur):
    """Seules les autorités de ca_file sont crues, jamais celles du système (que nats.c ajoute
    d'ordinaire) : le serveur présente un certificat de l'« autre » autorité, donnée à OpenSSL par
    SSL_CERT_FILE et SSL_CERT_DIR comme le ferait le magasin du système."""
    d = dossier()
    serveur = Serveur(d, cert="srv-autre.pem")
    relais = None
    try:
        serveur.demarrer()
        systeme = {"SSL_CERT_FILE": os.path.join(d, "autre-ca.pem"), "SSL_CERT_DIR": d}
        config_relais(d)
        relais = Relais(binaire, lanceur, d, env=systeme)
        time.sleep(3 * LENT)
        verifie("NATS connected" not in relais.journal(), "système : autorité du système refusée, jamais connecté")
        code = relais.arreter()
        verifie(code == 0, "système : arrêt, code %s" % code)
        # SSL_CERT_DIR seul, avec un vrai dossier d'autorités (noms hachés par « openssl rehash »,
        # comme /etc/ssl/certs). Le dossier brut d'au-dessus n'est pas lu par OpenSSL : sans ce cas,
        # retirer le détournement de SSL_CERT_DIR passait inaperçu (relecture du 02/12/2026).
        magasin = os.path.join(d, "magasin")
        os.mkdir(magasin)
        shutil.copy(os.path.join(d, "autre-ca.pem"), os.path.join(magasin, "autre-ca.pem"))
        subprocess.run(["openssl", "rehash", magasin], check=True, capture_output=True)
        verifie(len(os.listdir(magasin)) >= 2, "système : dossier d'autorités haché")
        config_relais(d)
        relais = Relais(binaire, lanceur, d, env={"SSL_CERT_DIR": magasin})
        time.sleep(3 * LENT)
        verifie("NATS connected" not in relais.journal(),
                "système : autorité d'un dossier du système (SSL_CERT_DIR haché) refusée, jamais connecté")
        code = relais.arreter()
        verifie(code == 0, "système : SSL_CERT_DIR : arrêt, code %s" % code)
        relais = None
        # Témoin : la même autorité, cette fois dans ca_file : connecté.
        config_relais(d, ca="autre-ca.pem")
        relais = Relais(binaire, lanceur, d)
        verifie(relais.attendre_journal("NATS connected"), "système : témoin, autorité dans ca_file, connecté")
    finally:
        if relais is not None:
            code = relais.arreter()
            verifie(code == 0, "système : arrêt, code %s" % code)
        serveur.arreter()
        shutil.rmtree(d, ignore_errors=True)


def essai_mot_de_passe_refuse(binaire, lanceur):
    """Le serveur NATS refuse le mot de passe (mauvais réglage, ou serveur relancé un moment avec
    un autre mot de passe) : caster-nats réessaie sans fin (contrat § 3) et publie ce qui attendait
    dès que le mot de passe redevient le bon. Par défaut, nats.c abandonne pour toujours après
    deux refus identiques : avant la correction, plus rien ne partait jusqu'à un redémarrage à la
    main, alors que le journal disait « retrying » (relecture du 02/12/2026)."""
    d = dossier()
    serveur = Serveur(d)
    conf = os.path.join(d, "nats.conf")
    bonne = open(conf).read()
    autre = bonne.replace(MDP, "autre-mdp-nats-essai-factice-5Kd9")
    relais = None
    abonne = None

    def refus():
        return open(os.path.join(d, "nats-server.log"), errors="replace").read().count("authentication error")
    try:
        # a. Refusé dès le démarrage : plus de deux essais, puis le bon mot de passe.
        ecrire(conf, autre)
        serveur.demarrer()
        config_relais(d)
        relais = Relais(binaire, lanceur, d)
        c = faux_caster(d)
        verifie(relais.attendre_journal("caster connected"), "refus : faux caster connecté")
        c.send(evt("alerte", 1))
        fin = time.monotonic() + 20 * LENT
        while time.monotonic() < fin and refus() < 4:
            time.sleep(0.2)
        verifie(refus() >= 4 and "NATS connected" not in relais.journal(),
                "refus : mot de passe refusé au démarrage : caster-nats réessaie toujours (%d refus vus)" % refus())
        serveur.arreter()
        ecrire(conf, bonne)
        serveur.demarrer()
        abonne = Abonne(d)
        r = abonne.attendre(lambda su, co: json.loads(co)["seq"] == 1, delai=20)
        verifie(r is not None, "refus : mot de passe rétabli : connecté, l'événement en attente est publié")
        # b. En cours de route : serveur relancé avec un autre mot de passe, puis avec le bon.
        abonne.fermer()
        abonne = None
        serveur.arreter()
        avant = refus()
        ecrire(conf, autre)
        serveur.demarrer()
        c.send(evt("alerte", 2))
        fin = time.monotonic() + 20 * LENT
        while time.monotonic() < fin and refus() < avant + 4:
            time.sleep(0.2)
        verifie(refus() >= avant + 4, "refus : en cours de route : caster-nats réessaie toujours (%d refus de plus)"
                % (refus() - avant))
        serveur.arreter()
        ecrire(conf, bonne)
        serveur.demarrer()
        abonne = Abonne(d)
        r = abonne.attendre(lambda su, co: json.loads(co)["seq"] == 2, delai=20)
        verifie(r is not None, "refus : en cours de route, mot de passe rétabli : l'événement en attente est publié")
        c.close()
    finally:
        if relais is not None:
            code = relais.arreter()
            verifie(code == 0, "refus : arrêt, code %s" % code)
            verifie("published 2, waiting 0" in relais.journal(), "refus : bilan : 2 publiés, 0 en attente")
            if echecs:
                print("---- caster-nats ----\n" + relais.journal())
        if abonne is not None:
            abonne.fermer()
        serveur.arreter()
        shutil.rmtree(d, ignore_errors=True)


def essai_poignee_tls_gelee(binaire, lanceur):
    """Un serveur qui annonce TLS (INFO) puis ne répond plus pendant la poignée TLS : caster-nats
    ne se connecte pas, reste vivant, lit toujours sa prise, et SIGTERM rend la main vite.
    nats.c 3.7 faisait cette poignée sur une prise bloquante, sans délai : l'arrêt restait
    retenu aussi longtemps que le serveur (corrigé en nats.c 3.15, délai de connexion)."""
    d = dossier()
    ecoute = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    ecoute.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ecoute.bind(("127.0.0.1", PORT_NATS))
    ecoute.listen(16)
    ouvertes = []
    bonjours = []
    fini = threading.Event()

    def servir():
        ecoute.settimeout(0.2)
        while not fini.is_set():
            try:
                c, _ = ecoute.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            ouvertes.append(c)
            c.sendall(b'INFO {"server_id":"gele","version":"2.10.7","proto":1,"host":"127.0.0.1",'
                      b'"port":%d,"tls_required":true,"auth_required":true,"max_payload":1048576}\r\n'
                      % PORT_NATS)
            # Le ClientHello arrive (enregistrement TLS « handshake », octet 0x16) ; il ne reçoit
            # jamais de réponse.
            c.settimeout(5 * LENT)
            try:
                bonjours.append(c.recv(1))
            except OSError:
                bonjours.append(b"")

    fil = threading.Thread(target=servir, daemon=True)
    fil.start()
    relais = None
    try:
        config_relais(d)
        relais = Relais(binaire, lanceur, d)
        time.sleep(4 * LENT)
        verifie(relais.proc.poll() is None, "poignée gelée : caster-nats toujours vivant")
        verifie(len(ouvertes) >= 1, "poignée gelée : caster-nats a bien tenté la connexion")
        verifie(b"\x16" in bonjours, "poignée gelée : la poignée TLS a bien commencé (ClientHello reçu)")
        verifie("NATS connected" not in relais.journal(), "poignée gelée : jamais connecté")
        c = faux_caster(d)
        verifie(relais.attendre_journal("caster connected"), "poignée gelée : prise du caster lue")
        c.sendall(evt("alerte", 1))
        code = relais.arreter(duree=30 * LENT)
        verifie(code == 0 and relais.duree < 5 * LENT,
                "poignée gelée : SIGTERM rend la main en %.1f s (code %s)" % (relais.duree, code))
        relais = None
        c.close()
    finally:
        fini.set()
        if relais is not None:
            relais.arreter()
        fil.join(5)
        ecoute.close()
        for c in ouvertes:
            c.close()
        shutil.rmtree(d, ignore_errors=True)


def principal():
    global LENT
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    caster = os.path.abspath(sys.argv[2])
    lanceur = sys.argv[3:]
    if lanceur:
        LENT = 6
    if shutil.which("nats-server") is None:
        verifie(False, "nats-server installé (paquet Ubuntu nats-server)")
    else:
        essai_configurations(binaire, lanceur)
        essai_bout_en_bout(binaire, lanceur, caster)
        essai_refus_et_file(binaire, lanceur)
        essai_autre_autorite(binaire, lanceur)
        essai_autorite_du_systeme(binaire, lanceur)
        essai_nats_gele(binaire, lanceur)
        essai_mot_de_passe_refuse(binaire, lanceur)
        essai_poignee_tls_gelee(binaire, lanceur)
    print("caster-nats : %d vérification(s), %d échec(s)" % (nb, len(echecs)))
    sys.exit(1 if echecs else 0)


if __name__ == "__main__":
    principal()
