"""Collecte d'une sourcetable fictive sur la boucle locale IPv4 uniquement."""

from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler
import os
from pathlib import Path
import resource
import secrets
from socketserver import ThreadingTCPServer
import ssl
import stat
import subprocess
import sys
import tempfile
from threading import Thread
import time


IP = "127.0.0.1"
TEMOIN = secrets.token_hex(18)
FIN = b"ENDSOURCETABLE\r\n"
STR = f"STR;A;{TEMOIN};RTCM 3.3;1077(1);2;GPS;test;FRA;46;2;0;0;test;none;N;N;;\r\n".encode()
TABLE = STR + FIN
MAX = 8 * 1024 * 1024


def certificat(dossier, nom, san):
    cle, crt = dossier / (nom + ".key"), dossier / (nom + ".crt")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=essai.invalid", "-addext", "subjectAltName=" + san,
                    "-keyout", cle, "-out", crt], check=True, capture_output=True, timeout=20)
    contexte = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    contexte.minimum_version = ssl.TLSVersion.TLSv1_2
    contexte.load_cert_chain(crt, cle)
    return contexte, str(crt)


class Partenaire(BaseHTTPRequestHandler):
    def do_GET(self):
        srv = self.server
        srv.appels.append((self.path, self.headers["Ntrip-Version"], self.headers["Host"],
                           self.headers["Authorization"], self.headers["Proxy-Authorization"],
                           self.headers["Cookie"]))
        corps, statut, surplus, lent = srv.reponse
        self.send_response_only(statut)
        if statut == 302:
            self.send_header("Location", f"https://{IP}:{srv.server_address[1]}/{TEMOIN}")
        self.send_header("Content-Type", "gnss/sourcetable")
        self.send_header("Content-Length", str(len(corps) + surplus))
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            if lent:
                for octet in corps:
                    self.wfile.write(bytes([octet]))
                    time.sleep(1)
            else:
                self.wfile.write(corps)
        except (ConnectionError, ssl.SSLError):
            pass  # Le client peut couper à la limite du corps ou du délai.


@contextmanager
def partenaire(contexte):
    # TCPServer évite la résolution inverse du nom de la machine par HTTPServer.
    with ThreadingTCPServer((IP, 0), Partenaire) as srv:
        srv.daemon_threads = True
        srv.socket = contexte.wrap_socket(srv.socket, server_side=True)
        srv.appels = []
        srv.reponse = TABLE, 200, 0, False
        travail = Thread(target=srv.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        travail.start()
        try:
            yield srv
        finally:
            srv.shutdown()
            travail.join()


def essai(collecteur, apercu, dossier):
    valide, autorite = certificat(dossier, "valide", "IP:" + IP)
    autre, autorite_autre = certificat(dossier, "autre", "DNS:essai.invalid")
    sorties = dossier / "copies"
    sorties.mkdir()
    cible = sorties / TEMOIN
    cible.write_bytes(FIN)
    os.utime(cible, (1, 1))
    local = dossier / "local"
    local.write_bytes(FIN)
    for nom in ("autorites", "liens"):
        (dossier / nom).mkdir()
    lien, tube = dossier / "liens" / "lien", dossier / "liens" / "tube"
    lien.symlink_to(cible.resolve())
    os.mkfifo(tube)

    def instantane():
        s = cible.stat()
        return s.st_ino, s.st_mtime_ns, cible.read_bytes(), sorted(sorties.iterdir())

    def verifier(srv, code, *, ca=autorite, fichier=cible, arguments=None, appel=True):
        port = str(srv.server_address[1])
        if arguments is None:
            arguments = ["--collecter", IP, port, "--sortie", fichier]
        proxy = "http://" + IP + ":" + port
        env = dict(os.environ, SSL_CERT_FILE=ca, SSL_CERT_DIR=str(dossier / "autorites"),
                   HTTPS_PROXY=proxy, https_proxy=proxy, ALL_PROXY=proxy, all_proxy=proxy,
                   NO_PROXY="", no_proxy="")
        avant = instantane()
        srv.appels.clear()
        debut = time.time_ns()
        resultat = subprocess.run([collecteur, *arguments], capture_output=True, env=env, timeout=22)
        fin = time.time_ns()
        assert TEMOIN.encode() not in resultat.stdout + resultat.stderr
        assert resultat.returncode == code, (resultat.returncode, resultat.stderr[:500])
        assert not resultat.stdout
        attendu = [("/", "Ntrip/2.0", IP + ":" + port, None, None, None)] if appel else []
        assert srv.appels == attendu, srv.appels
        if code:
            assert resultat.stderr.startswith(b"mh-amonts-collecte ")
            assert resultat.stderr.count(b"\n") == 1
            assert instantane() == avant
        else:
            assert not resultat.stderr
            s = cible.stat()
            assert debut <= s.st_mtime_ns <= fin
            assert s.st_ino != avant[0] and stat.S_IMODE(s.st_mode) == 0o600
            assert cible.read_bytes() == srv.reponse[0]
            assert list(sorties.iterdir()) == [cible]
        return resultat.stderr

    def previsualiser(age, decision, code=0):
        resultat = subprocess.run([apercu, "--age-max", "60", "--local", "0", local, "--tls-strict",
                                   "--amont", "10", age, cible, "--tls", "verifie"],
                                  capture_output=True, timeout=10)
        assert resultat.returncode == code, resultat.stderr[:500]
        assert TEMOIN.encode() not in resultat.stdout + resultat.stderr
        if code:
            assert not resultat.stdout and resultat.stderr.startswith(b"mh-amonts ")
        else:
            assert not resultat.stderr
            assert resultat.stdout.splitlines()[1:] == [decision + b"\t-\t-\tverifie"]

    # Un certificat de confiance sans la bonne IP ne valide pas le serveur.
    with partenaire(autre) as srv:
        verifier(srv, 1, ca=autorite_autre, appel=False)

    with partenaire(valide) as srv:
        port = str(srv.server_address[1])
        for hote in ("", "http://" + IP, "https://" + IP, TEMOIN + "@" + IP,
                     IP + "/x", IP + "?" + TEMOIN, IP + "#x", IP + "\r\n", "a..b"):
            verifier(srv, 2, arguments=["--collecter", hote, port, "--sortie", cible], appel=False)
        for valeur in ("0", "65536", "1/x", TEMOIN):
            verifier(srv, 2, arguments=["--collecter", IP, valeur, "--sortie", cible], appel=False)
        for arguments in ([], [IP, port, "--sortie", cible],
                          ["--collecter", IP, port, "--sortie", cible, "--insecure"],
                          ["--collecter", IP, port, "--sortie", "https://" + TEMOIN]):
            verifier(srv, 2, arguments=arguments, appel=False)
        for fichier in (lien, tube, sorties):
            verifier(srv, 1, fichier=fichier, appel=False)
        assert lien.is_symlink() and stat.S_ISFIFO(tube.stat().st_mode)

        # Bonne IP, certificat inconnu. Puis collecte valide sans suivre les variables de proxy.
        verifier(srv, 1, ca=autorite_autre, appel=False)
        with cible.open("rb") as lecture:
            verifier(srv, 0)
            assert lecture.read() == FIN
        previsualiser("auto", b"10\t1\tretenu")
        date = cible.stat().st_mtime_ns
        os.utime(cible, (1, 1))
        previsualiser("auto", b"10\t0\tobsolete")
        previsualiser("0", b"10\t1\tretenu")
        futur = time.time() + 3600
        os.utime(cible, (futur, futur))
        previsualiser("auto", None, 1)
        os.utime(cible, ns=(date, date))

        # Le sous-processus hérite d'une limite qui permet le premier octet seul.
        # L'échec en cours d'écriture doit laisser la copie et le répertoire intacts.
        limites = resource.getrlimit(resource.RLIMIT_FSIZE)
        try:
            resource.setrlimit(resource.RLIMIT_FSIZE, (1, limites[1]))
            erreur = verifier(srv, 1)
        finally:
            resource.setrlimit(resource.RLIMIT_FSIZE, limites)
        assert erreur == "mh-amonts-collecte écriture impossible\n".encode()

        # Échec HTTP, redirection, corps tronqué malgré un marqueur final, table invalide.
        for statut in (206, 302, 401, 503):
            srv.reponse = TABLE, statut, 0, False
            verifier(srv, 1)
        srv.reponse = TABLE, 200, 1, False
        verifier(srv, 1)
        for corps in (b"", STR, STR + b"STR;incomplet\r\n" + FIN, TABLE + STR, TABLE + FIN,
                      b"#\x00\n" + TABLE, b"#\xff\n" + TABLE, b"#" * 8193 + b"\n" + TABLE,
                      STR * 65537 + FIN):
            srv.reponse = corps, 200, 0, False
            verifier(srv, 1)

        # Une table complète juste à la limite est acceptée. Un seul octet en plus est refusé.
        corps = (b"#" * 8191 + b"\n") * (MAX // 8192 - 1) + b"\n" * (8192 - len(FIN)) + FIN
        assert len(corps) == MAX
        srv.reponse = corps, 200, 0, False
        verifier(srv, 0)
        srv.reponse = b"\n" + corps, 200, 0, False
        verifier(srv, 1)
        srv.reponse = FIN, 200, 0, False
        verifier(srv, 0)

        # Un octet par seconde ne déclenche pas le délai d'inactivité de cinq secondes.
        srv.reponse = TABLE, 200, 0, True
        debut = time.monotonic()
        verifier(srv, 1)
        assert 14 <= time.monotonic() - debut < 22


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="amonts-collecte-", dir=".") as racine:
        essai(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(racine))
    print("mh-amonts-collecte — HTTPS local, contrôles TLS, limites, datation et conservation vérifiés")
