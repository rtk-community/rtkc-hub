"""Relais du Hub. Tout est fictif et confiné à 127.0.0.1, y compris les proxys."""

from contextlib import ExitStack, contextmanager
import os
import secrets
import select
import socket
import subprocess
import sys
import time


IP = "127.0.0.1"
TEMOIN = secrets.token_hex(18).encode()
DELAI_MS = 180
ICY = b"ICY 200 OK\r\n"
HTTP = b"HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n"
SUCCES = (b"HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n"
          b"Cache-Control: no-store\r\nConnection: close\r\n\r\n")
REFUS = b"HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"
ECHEC = b"HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"


def recevoir(s, attendu):
    contenu = bytearray()
    while len(contenu) < len(attendu):
        bloc = s.recv(len(attendu) - len(contenu))
        assert bloc, ("flux tronqué", len(contenu), len(attendu))
        contenu.extend(bloc)
    assert contenu == attendu, "octets inattendus"


def silence(s, duree=0):
    assert not select.select([s], [], [], duree)[0], "activité imprévue"


def ecoute():
    s = socket.socket()
    s.settimeout(4)
    s.bind((IP, 0))
    s.listen()
    return s


def arguments(port, amont):
    return ["--ecoute", str(port), "--amont-local", str(amont),
            "--point-fixe", "Base_1", "--attente-ms", str(DELAI_MS)]


def verifier_options(exe):
    args = arguments(2100, 2101)
    erreurs = [[], args[:-1], args + ["--proxy", TEMOIN.decode()]]
    for indice, mauvais in ((1, ["0", "0123", "0.0.0.0:2100", "65536"]),
                            (3, ["2100", "-1", "127.0.0.1", "https://exemple.invalid"]),
                            (5, ["", ".", "..", "a" * 101, "x/y", "vRs_A", "VBS", "nEaR4",
                                 TEMOIN.decode() + "@a", "a\r\nX: b"]),
                            (7, ["0", "60001", "1.5", "9" * 40])):
        for valeur in mauvais:
            erreurs.append([*args[:indice], valeur, *args[indice + 1:]])
    for erreur in erreurs:
        p = subprocess.run([exe, *erreur], capture_output=True, timeout=4)
        assert p.returncode == 2 and not p.stdout, p.returncode
        assert p.stderr.startswith(b"mh-relais ") and p.stderr.count(b"\n") == 1
        assert TEMOIN not in p.stderr


@contextmanager
def relais(exe, amont, proxy):
    with ecoute() as reservation:
        port = reservation.getsockname()[1]
    url = f"http://{IP}:{proxy.getsockname()[1]}"
    env = dict(os.environ, HTTP_PROXY=url, http_proxy=url, HTTPS_PROXY=url, https_proxy=url,
               ALL_PROXY=url, all_proxy=url, NO_PROXY="", no_proxy="")
    p = subprocess.Popen([exe, *arguments(port, amont.getsockname()[1])], env=env,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        limite = time.monotonic() + 4
        while True:
            try:
                # Accepter une connexion sans requête n'ouvre aucun amont.
                with socket.create_connection((IP, port), timeout=1):
                    break
            except ConnectionRefusedError:
                if time.monotonic() >= limite or p.poll() is not None:
                    raise
                time.sleep(0.01)
        silence(amont, 0.02)
        yield port
    finally:
        if p.poll() is None:
            p.terminate()
        try:
            sortie, erreurs = p.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            p.kill()
            p.communicate()
            raise
        assert TEMOIN not in sortie + erreurs
        assert p.returncode == 0 and not sortie and not erreurs, (p.returncode, erreurs[:500])
        silence(proxy)


def abonner(port, *, ancien=False, lent=False):
    s = socket.socket()
    if lent:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    s.settimeout(4)
    s.connect((IP, port))
    if ancien:
        s.sendall(b"GET /Base_1 HTTP/1.0\r\n\r\n")
    else:
        s.sendall(f"GET /Base_1 HTTP/1.1\r\nHost: {IP}:{port}\r\n".encode())
        s.sendall(b"Ntrip-Version: Ntrip/2.0\r\nUser-Agent: " + TEMOIN + b"\r\n\r\n")
    return s


def accepter(amont):
    s, adresse = amont.accept()
    assert adresse[0] == IP
    s.settimeout(4)
    requete = bytearray()
    while b"\r\n\r\n" not in requete:
        bloc = s.recv(1024)
        assert bloc and len(requete) < 1024
        requete.extend(bloc)
    lignes = requete.split(b"\r\n")
    assert TEMOIN not in requete
    assert lignes[:2] == [b"GET /Base_1 HTTP/1.1", f"Host: {IP}:{amont.getsockname()[1]}".encode()]
    assert lignes[2].startswith(b"User-Agent: NTRIP RtkcHub-relais/")
    assert lignes[3:] == [b"Ntrip-Version: Ntrip/2.0", b"Connection: close", b"", b""]
    return s


def verifier_refus(port, amont):
    simple = b"GET /Base_1 HTTP/1.0\r\n"
    essais = [b"POST /Base_1 HTTP/1.0\r\n", b"GET /base_1 HTTP/1.0\r\n",
              b"GET /Base_1?pos=1 HTTP/1.0\r\n", b"GET http://127.0.0.1/Base_1 HTTP/1.0\r\n",
              b"GET /Base_1 HTTP/1.1\r\n", simple + b"Host: exemple.invalid\r\n",
              simple + b"Content-Length: 1\r\n", simple + b"User-Agent: " + b"a" * 8100 + b"\r\nX: b\r\n"]
    for champ in (b"Authorization", b"Proxy-Authorization", b"Cookie", b"Ntrip-GGA", b"Origin"):
        essais.append(simple + champ + b": " + TEMOIN + b"\r\n")
    for essai in essais:
        with socket.create_connection((IP, port), timeout=4) as s:
            s.sendall(essai + b"\r\n")
            recevoir(s, REFUS)
            assert s.recv(1) == b""
    with socket.create_connection((IP, port), timeout=4) as s:
        s.sendall(b"x" * 8192)
        recevoir(s, REFUS)
    silence(amont, 0.03)


def verifier_erreurs(port, amont):
    for erreur in [b"HTTP/1.1 302 Found\r\nLocation: /" + TEMOIN + b"\r\n\r\n",
                   b"HTTP/1.1 401 Unauthorized\r\n\r\n", b"SOURCETABLE 200 OK\r\n\r\n",
                   b"HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\n",
                   HTTP + b"Content-Encoding: gzip\r\n\r\n", b"x" * 8192]:
        with abonner(port) as client, accepter(amont) as source:
            source.sendall(erreur)
            recevoir(client, ECHEC)
            assert client.recv(1) == source.recv(1) == b""
            silence(amont)


def verifier_cycles(port, amont):
    for cycle in range(20):
        with ExitStack() as ressources:
            clients = [ressources.enter_context(abonner(port, ancien=i == 0)) for i in range(10)]
            source = ressources.enter_context(accepter(amont))
            silence(clients[0])
            if cycle % 2:
                source.sendall(ICY)
            else:
                source.sendall(HTTP)
                source.sendall(b"Transfer-Encoding: chunked\r\n\r\n")
            for i, client in enumerate(clients):
                recevoir(client, ICY if i == 0 else SUCCES)
            silence(amont)
            bloc = b"\xd3\x00\x02" + bytes([cycle, 255]) + b"\x00\r\n"
            if cycle % 2:
                source.sendall(bloc)
            else:
                source.sendall(b"3\r\n" + bloc[:3] + b"\r\n5\r\n")
                source.sendall(bloc[3:] + b"\r\n")
            for client in clients:
                recevoir(client, bloc)
            for client in clients[:-1]:
                client.close()
            if cycle == 0:
                # Celui qui reste maintient la liaison au-delà du délai.
                silence(source, DELAI_MS / 1000 + 0.05)
                source.sendall(b"1\r\nZ\r\n")
                recevoir(clients[-1], b"Z")
            debut = time.monotonic()
            clients[-1].close()
            if cycle == 0:
                # Retour avant fermeture, sans nouvelle connexion ni répétition.
                silence(source, DELAI_MS / 4000)
                with abonner(port) as retour:
                    recevoir(retour, SUCCES)
                    silence(source, DELAI_MS / 1000 + 0.05)
                    source.sendall(b"1\r\nX\r\n")
                    recevoir(retour, b"X")
                    debut = time.monotonic()
            assert source.recv(1) == b"", "écriture amont imprévue"
            assert DELAI_MS / 1000 - 0.025 <= time.monotonic() - debut < 2
            silence(amont)


def verifier_fin(port, amont):
    with abonner(port) as a, abonner(port) as b, accepter(amont) as source:
        source.sendall(HTTP + b"Transfer-Encoding: chunked\r\n\r\n")
        for client in (a, b):
            recevoir(client, SUCCES)
        a.sendall(b"$GPGGA," + TEMOIN + b"\r\n")
        assert a.recv(1) == b""
        silence(source)
        source.sendall(b"4\r\nABCD\r\n0\r\n\r\n")
        recevoir(b, b"ABCD")
        assert b.recv(1) == source.recv(1) == b""
    with abonner(port) as client, accepter(amont) as source:
        source.sendall(HTTP + b"\r\n\x00\xff")
        source.shutdown(socket.SHUT_WR)
        recevoir(client, SUCCES + b"\x00\xff")
        assert client.recv(1) == b""
    silence(amont, 0.03)


def verifier_client_lent(port, amont):
    with abonner(port, lent=True) as lent, abonner(port) as rapide, accepter(amont) as source:
        source.sendall(HTTP + b"\r\n")
        for client in (lent, rapide):
            recevoir(client, SUCCES)
        # Le tampon TCP du noyau s'ajoute à la file de l'application.
        bloc = bytes(range(256)) * 256
        for _ in range(192):
            source.sendall(bloc)
            recevoir(rapide, bloc)
        nombre = 0
        while donnees := lent.recv(65536):
            nombre += len(donnees)
        assert nombre < len(bloc) * 192, "le retardataire est resté abonné"
        source.sendall(b"FIN")
        recevoir(rapide, b"FIN")
        silence(amont)


def essai(exe):
    verifier_options(exe)
    with ecoute() as amont, ecoute() as proxy, relais(exe, amont, proxy) as port:
        verifier_refus(port, amont)
        verifier_erreurs(port, amont)
        verifier_cycles(port, amont)
        verifier_fin(port, amont)
        verifier_client_lent(port, amont)
    print("mh-relais OK — 20 cycles de 10 abonnés, refus, reprise et isolement du client lent")


if __name__ == "__main__":
    essai(sys.argv[1])
