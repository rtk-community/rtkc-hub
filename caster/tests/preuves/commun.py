# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Outils communs des preuves en boîte noire (tests/preuves/CRITERES.md).

Chaque preuve (tls.py, proxy.py, synchro.py, gelf.py, rtcm.py, quotas.py, ipv6.py) se lance par :

    python3 -I tests/preuves/NOM.py BINAIRE [LANCEUR…]

et ne connaît du caster que sa ligne de commande, ses fichiers, le réseau (127.0.0.1 et ::1) et
ce qu'il écrit. Ports : CASTER_PREUVES_PORT (24500 par défaut) et les neuf suivants. Sortie : une
ligne « ÉCHEC [critère] … » par critère en échec, puis un bilan ; la dernière ligne nomme les
critères en échec (lue par rouge.py). Code 0 : vert ; 1 : rouge ; 77 : non joué (jamais en CI).
Bibliothèque standard de Python seulement.
"""
import base64
import hashlib
import os
import random
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

PORT = int(os.environ.get("CASTER_PREUVES_PORT", "24500"))
LENT = 1.0  # facteur des délais (mis à 10 par arguments() sous un lanceur : valgrind)

_echecs = []   # (critère, texte)
_nb = 0


def arguments():
    """Rend (binaire, lanceur) ; règle le facteur des délais."""
    global LENT
    if len(sys.argv) < 2:
        print("usage : %s BINAIRE [LANCEUR…]" % sys.argv[0])
        sys.exit(2)
    lanceur = sys.argv[2:]
    if lanceur:
        LENT = 10.0
    return os.path.abspath(sys.argv[1]), lanceur


def verifie(critere, cond, texte):
    """Compte une vérification du critère (T1, Q7…) ; rend cond."""
    global _nb
    _nb += 1
    if not cond:
        _echecs.append((critere, texte))
        print("ÉCHEC [%s] %s" % (critere, texte), flush=True)
    return bool(cond)


def bilan(nom):
    """Écrit le bilan et sort : 0 sans échec, 1 sinon."""
    crit = sorted({c for c, _ in _echecs})
    print("preuve %s : %d vérifications, %d échec(s)" % (nom, _nb, len(_echecs)))
    print("CRITERES_EN_ECHEC: %s" % (" ".join(crit) if crit else "aucun"), flush=True)
    sys.exit(1 if _echecs else 0)


# ---- Données fabriquées -------------------------------------------------------------------

def crc24q(octets):
    crc = 0
    for b in octets:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(message):
    """Trame RTCM 3 autour d'un message (0 à 1 023 octets) : D3, longueur, message, CRC-24Q."""
    assert len(message) <= 1023
    t = bytes([0xD3, len(message) >> 8, len(message) & 0xFF]) + bytes(message)
    return t + crc24q(t).to_bytes(3, "big")


def trame_type(numero, longueur, alea):
    """Trame au type `numero` (12 premiers bits), `longueur` octets de message (≥ 2), reste tiré."""
    m = bytearray(alea.getrandbits(8) for _ in range(longueur))
    m[0] = numero >> 4
    m[1] = ((numero & 0xF) << 4) | (m[1] & 0xF)
    return trame(m)


def jeu_de_trames(n, graine):
    """n trames fabriquées, types et longueurs variés (6 à 1 029 octets de trame)."""
    alea = random.Random(graine)
    types = (1005, 1006, 1019, 1033, 1074, 1077, 1084, 1087, 1094, 1097, 1124, 1127, 1230, 4072)
    sortie = [trame(b""), trame_type(1005, 1023, alea)]  # les deux bornes de longueur
    while len(sortie) < n:
        sortie.append(trame_type(alea.choice(types), alea.randint(2, 1023 if alea.random() < 0.2 else 200), alea))
    return sortie


def empreinte(octets):
    return "%d octets, sha256 %s" % (len(octets), hashlib.sha256(octets).hexdigest())


def b64(utilisateur, mdp):
    return base64.b64encode(("%s:%s" % (utilisateur, mdp)).encode()).decode()


# ---- Réseau -------------------------------------------------------------------------------

def cnx(port, src=None, hote="127.0.0.1", delai=5.0):
    """Connexion TCP ; src : adresse de départ (127.0.0.X)."""
    return socket.create_connection((hote, port), timeout=delai * LENT, source_address=(src, 0) if src else None)


def lire(s, delai=3.0, jusqua=None, n=None):
    """Lit jusqu'à la fin, au motif, à n octets ou au délai. Rend (octets, 'EOF'|'DÉLAI'|'OK')."""
    fin = time.monotonic() + delai * LENT
    data = b""
    while True:
        if jusqua is not None and jusqua in data:
            return data, "OK"
        if n is not None and len(data) >= n:
            return data, "OK"
        if hasattr(s, "pending") and s.pending():
            pret = True
        else:
            reste = fin - time.monotonic()
            if reste <= 0:
                return data, "DÉLAI"
            pret = bool(select.select([s], [], [], reste)[0])
        if not pret:
            return data, "DÉLAI"
        try:
            d = s.recv(65536)
        except (ConnectionResetError, BrokenPipeError):
            return data, "EOF"
        except socket.timeout:
            return data, "DÉLAI"
        except OSError as e:  # ssl : lecture qui demande encore des octets, fin sans close_notify
            if e.__class__.__name__ in ("SSLWantReadError", "SSLWantWriteError"):
                select.select([s], [], [], 0.05)
                continue
            return data, "EOF"
        if not d:
            return data, "EOF"
        data += d


def requete(texte, port, src=None, hote="127.0.0.1", delai=3.0):
    """Envoie une requête, lit la réponse jusqu'à la fermeture. Rend (octets, état)."""
    try:
        s = cnx(port, src, hote)
    except OSError:
        return b"", "REFUS"
    try:
        s.sendall(texte if isinstance(texte, bytes) else texte.encode("latin-1"))
        return lire(s, delai)
    except OSError:
        return b"", "EOF"
    finally:
        s.close()


def tete(d):
    return d.split(b"\r\n")[0].decode("latin-1")


def source2(port, montage, utilisateur, mdp, chunked=False, src=None, hote="127.0.0.1", enveloppe=None):
    """Source NTRIP 2 (POST). Rend (prise, réponse) ; enveloppe : fonction TLS facultative."""
    s = cnx(port, src, hote)
    if enveloppe is not None:
        s = enveloppe(s)
    s.sendall(("POST /%s HTTP/1.1\r\nHost: essai\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP preuve\r\n"
               "Authorization: Basic %s\r\n%s\r\n" % (montage, b64(utilisateur, mdp),
                                                    "Transfer-Encoding: chunked\r\n" if chunked else "")).encode())
    d, _ = lire(s, 3, jusqua=b"\r\n\r\n")
    return s, d


def rover(port, montage, ntrip=1, src=None, hote="127.0.0.1", enveloppe=None, entetes=""):
    """Rover NTRIP 1 ou 2. Rend (prise, en-tête de réponse, octets de flux déjà lus)."""
    s = cnx(port, src, hote)
    if enveloppe is not None:
        s = enveloppe(s)
    if ntrip == 2:
        s.sendall(("GET /%s HTTP/1.1\r\nHost: essai\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP preuve\r\n%s\r\n"
                   % (montage, entetes)).encode())
    else:
        s.sendall(("GET /%s HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n%s\r\n" % (montage, entetes)).encode())
    d, _ = lire(s, 3, jusqua=b"\r\n\r\n")
    t, sep, reste = d.partition(b"\r\n\r\n")
    return s, t + sep, reste


def servi(entete):
    """Vrai si l'en-tête de réponse d'un rover dit que le flux commence."""
    return entete.startswith(b"ICY 200 OK") or (entete.startswith(b"HTTP/1.1 200 OK") and b"gnss/data" in entete)


def envoyer_trames(s, trames, chunked=False, par=25, pause=0.02):
    """Envoie les trames par paquets de `par` ; rend les octets de flux (avant le chunked)."""
    flux = b"".join(trames)
    for i in range(0, len(trames), par):
        bloc = b"".join(trames[i:i + par])
        if chunked:
            bloc = b"%x\r\n" % len(bloc) + bloc + b"\r\n"
        s.sendall(bloc)
        time.sleep(pause)
    return flux


def recevoir_flux(s, attendu, deja=b"", delai=10.0):
    """Lit le flux d'un rover jusqu'à la longueur attendue (ou le délai). Rend les octets."""
    d, _ = lire(s, delai, n=len(attendu) - len(deja)) if len(deja) < len(attendu) else (b"", "OK")
    plus, _ = lire(s, 0.3)  # un octet de trop se verrait ici
    return deja + d + plus


def identique(critere, recu, attendu, texte):
    return verifie(critere, recu == attendu, "%s : reçu %s, attendu %s" % (texte, empreinte(recu), empreinte(attendu)))


def port_libre_udp(famille=socket.AF_INET, hote="127.0.0.1"):
    """Prise UDP liée à un port libre (récepteur GELF de l'essai)."""
    u = socket.socket(famille, socket.SOCK_DGRAM)
    u.bind((hote, 0))
    u.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    return u


def ecoute(port=0, famille=socket.AF_INET, hote="127.0.0.1"):
    """Prise TCP en écoute de l'essai (faux amont, faux pair)."""
    e = socket.socket(famille, socket.SOCK_STREAM)
    e.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    e.bind((hote, port))
    e.listen(64)
    return e


def accepter(e, delai):
    """Attend une connexion sur l'écoute de l'essai ; rend (prise, instant) ou (None, None)."""
    if not select.select([e], [], [], delai * LENT)[0]:
        return None, None
    s, _ = e.accept()
    return s, time.monotonic()


# ---- Le caster ----------------------------------------------------------------------------

class Caster:
    """Une instance du caster dans un dossier temporaire. `fichiers` : {nom: texte ou octets},
    ou {nom: (contenu, mode)}. Avec « with » : lancé à l'entrée, arrêté et vérifié à la sortie."""

    def __init__(self, nom, binaire, lanceur, fichiers, port, secrets=(), critere_arret="ARRÊT",
                 critere_secrets="SECRETS", hote="127.0.0.1"):
        self.nom, self.binaire, self.lanceur, self.port, self.hote = nom, binaire, lanceur, port, hote
        self.secrets, self.critere_arret, self.critere_secrets = list(secrets), critere_arret, critere_secrets
        self.travail = tempfile.mkdtemp(prefix="caster-preuve-%s-" % nom)
        self.proc = None
        for chemin, contenu in fichiers.items():
            self.ecrire(chemin, contenu)

    def ecrire(self, chemin, contenu):
        """Pose un fichier (par renommage : jamais lu à moitié par un rechargement)."""
        mode = 0o644
        if isinstance(contenu, tuple):
            contenu, mode = contenu
        p = os.path.join(self.travail, chemin)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".tmp", "wb") as f:
            f.write(contenu if isinstance(contenu, bytes) else contenu.encode())
        os.chmod(p + ".tmp", mode)
        os.replace(p + ".tmp", p)

    def lancer(self, attente=30.0):
        """Lance le caster ; rend vrai s'il écoute sur son port."""
        self.sortie = open(os.path.join(self.travail, "sortie.txt"), "ab")
        self.proc = subprocess.Popen(self.lanceur + [self.binaire, "-c", os.path.join(self.travail, "caster.yaml")],
                                     cwd=self.travail, stdout=self.sortie, stderr=subprocess.STDOUT)
        fin = time.monotonic() + attente * LENT
        famille = socket.AF_INET6 if ":" in self.hote else socket.AF_INET
        while time.monotonic() < fin and self.proc.poll() is None:
            s = socket.socket(famille, socket.SOCK_STREAM)
            s.settimeout(0.3)
            try:
                s.connect((self.hote, self.port))
                return True
            except OSError:
                time.sleep(0.1)
            finally:
                s.close()
        return False

    def code_de_sortie(self, delai=15.0):
        """Attend la fin du processus (démarrage refusé) ; rend son code, ou None s'il tourne."""
        try:
            return self.proc.wait(delai * LENT)
        except subprocess.TimeoutExpired:
            return None

    def signal(self, sig):
        self.proc.send_signal(sig)

    def lire_fichier(self, nom):
        try:
            with open(os.path.join(self.travail, nom), "rb") as f:
                return f.read().decode("utf-8", "replace")
        except OSError:
            return ""

    def journal(self, nom="caster.log"):
        return self.lire_fichier(nom)

    def tout_ecrit(self):
        """Tout ce que le caster a écrit comme texte : journaux et sortie (fichiers *.log*, sortie.txt)."""
        t = ""
        for racine, _, noms in os.walk(self.travail):
            for n in sorted(noms):
                if ".log" in n or n == "sortie.txt":
                    t += self.lire_fichier(os.path.relpath(os.path.join(racine, n), self.travail))
        return t

    def attendre_journal(self, motif, delai=5.0, nom="caster.log", fois=1):
        fin = time.monotonic() + delai * LENT
        while True:
            if self.journal(nom).count(motif) >= fois:
                return True
            if time.monotonic() > fin:
                return False
            time.sleep(0.05)

    def arreter(self):
        """SIGTERM, code 0 attendu ; puis secrets cherchés dans tout ce qui est écrit."""
        if self.proc is not None and self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                code = self.proc.wait(60 * LENT)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                code = self.proc.wait()
            verifie(self.critere_arret, code == 0, "%s : arrêt par SIGTERM, code %s (0 attendu)" % (self.nom, code))
        if self.proc is not None:
            self.sortie.close()
        ecrit = self.tout_ecrit()
        for s in self.secrets:
            verifie(self.critere_secrets, s not in ecrit, "%s : secret « %s… » trouvé dans les journaux ou la sortie"
                    % (self.nom, s[:12]))
        if _echecs and os.environ.get("PREUVES_JOURNAUX"):
            print("---- écrit par le caster (%s) ----\n%s" % (self.nom, ecrit))

    def __enter__(self):
        if not self.lancer():
            verifie("DÉMARRAGE", False, "%s : le caster ne démarre pas (%s)"
                    % (self.nom, self.lire_fichier("sortie.txt").strip()[-300:]))
        return self

    def __exit__(self, *_):
        try:
            self.arreter()
        finally:
            shutil.rmtree(self.travail, ignore_errors=True)
        return False


def proteger(critere, jouer, *arguments):
    """Joue une partie d'essai ; une erreur de l'essai lui-même (connexion refusée, prise fermée…)
    devient un échec du critère donné, pour que le bilan soit toujours écrit."""
    try:
        jouer(*arguments)
    except Exception as x:   # noqa: BLE001 : toute erreur de l'essai est un échec nommé
        import traceback
        verifie(critere, False, "essai interrompu : %s : %s (%s)" % (
            type(x).__name__, x, traceback.format_exc().strip().splitlines()[-3].strip()))


def refus_de_demarrer(critere, nom, binaire, lanceur, fichiers, port, texte, secrets=(), critere_secrets="SECRETS"):
    """Le caster doit sortir avec le code 1 sans ouvrir son port ; aucun secret dans ce qu'il écrit."""
    c = Caster(nom, binaire, lanceur, fichiers, port)
    try:
        ouvert = c.lancer(attente=4.0)
        code = c.code_de_sortie(10.0) if not ouvert else None
        verifie(critere, not ouvert and code == 1, "%s : code %s, port %s (code 1 et port fermé attendus)"
                % (texte, code, "ouvert" if ouvert else "fermé"))
        c.sortie.flush()
        ecrit = c.tout_ecrit()
        for s in secrets:
            verifie(critere_secrets, s not in ecrit, "%s : secret « %s… » trouvé dans les journaux ou la sortie" % (nom, s[:12]))
        return ecrit
    finally:
        if c.proc is not None and c.proc.poll() is None:
            c.proc.kill()
            c.proc.wait()
        c.sortie.close()
        shutil.rmtree(c.travail, ignore_errors=True)


SOURCETABLE = ("CAS;essai.invalid;2101;E;E;0;FRA;48.85;2.35;0.0.0.0;0;http://essai.invalid/\n"
               "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
               "STR;BASE2;Lyon;RTCM 3.3;;2;GPS;E;FRA;45.76;4.84;0;0;E;none;B;N;0;\n")
MDP_BASE1 = "mdp-factice-base-un"
MDP_BASE2 = "mdp-factice-base-deux"
AUTH = "BASE1:base1:%s\nBASE2:base2:%s\n" % (MDP_BASE1, MDP_BASE2)


def certificat(nom, cle="ec"):
    """Clé et certificat auto-signé (PEM) faits par openssl dans un dossier temporaire effacé
    aussitôt : jamais dans Git. Rend (chaîne, clé)."""
    d = tempfile.mkdtemp(prefix="caster-preuve-cert-")
    try:
        algo = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1"] if cle == "ec" else ["-newkey", "rsa:2048"]
        subprocess.run(["openssl", "req", "-x509"] + algo + ["-nodes", "-keyout", os.path.join(d, "k.pem"),
                        "-out", os.path.join(d, "c.pem"), "-days", "2", "-subj", "/CN=" + nom],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(os.path.join(d, "c.pem")) as c, open(os.path.join(d, "k.pem")) as k:
            return c.read(), k.read()
    finally:
        shutil.rmtree(d, ignore_errors=True)


def der(pem):
    return base64.b64decode("".join(x for x in pem.splitlines() if x and not x.startswith("-----")))
