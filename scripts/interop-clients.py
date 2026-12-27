#!/usr/bin/env python3
"""Clients NTRIP du marché contre le caster du dépôt, en boucle locale.

Rien n'écoute ailleurs que sur 127.0.0.1. Le montage direct reçoit deux
trames synthétiques. Le banc utilise le lanceur C23 ou le binaire E2E_CASTER.

Le script échoue si le caster ne parle pas NTRIP, ou si str2str est exigé
(INTEROP_EXIGER_STR2STR=1) et ne reçoit rien. BNC n'est pas empaqueté dans
Ubuntu : son absence est notée, pas une erreur. INTEROP_GGA_60=1 ajoute
la cadence de 60 s (une minute de plus).
"""
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MDP = "local-test-only"
MONT = "TEST"
# Station fictive 1, position ECEF (6378137, 0, 0) en mètres, puis GPS MSM7
# à une cellule (G01, L1 C/A). Le test indépendant recalcule les deux CRC-24Q.
RTCM = bytes.fromhex(
    "d3 00 13 3e d0 01 02 0e d9 aa 78 90 00 00 00 00 00 00 00 00 00 00 34 65 5e "
    "d3 00 24 43 50 01 0a 4c b8 00 40 00 40 00 00 00 00 00 00 00 20 00 00 00 "
    "53 41 00 00 00 00 19 00 00 32 12 c5 00 00 00 5b 72 f6"
)


def port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def nmea(corps):
    s = 0
    for c in corps:
        s ^= ord(c)
    return f"${corps}*{s:02X}\r\n".encode()


def gga():
    return nmea("GPGGA,120000.00,4357.0000,N,00448.6000,E,1,08,1.0,23.0,M,48.0,M,,")


def lire_jusqua(sock, marque, plafond=3.0):
    sock.settimeout(0.4)
    data = b""
    fin = time.monotonic() + plafond
    while (marque is None or marque not in data) and time.monotonic() < fin:
        try:
            bloc = sock.recv(4096)
        except socket.timeout:
            continue
        if not bloc:
            break
        data += bloc
    return data


def construire():
    nom = os.environ.get("E2E_CASTER") or subprocess.check_output(
        ["sh", str(ROOT / "scripts" / "caster-c23.sh")], text=True
    ).strip()
    binaire = Path(nom).resolve()
    if not binaire.is_file() or not os.access(binaire, os.X_OK):
        raise SystemExit(f"Binaire du caster C23 introuvable ou non exécutable ({binaire})")
    return binaire


def demarrer(dossier, p, binaire):
    (dossier / "source.auth").write_text(f"{MONT}:{MONT}:{MDP}\n", encoding="utf-8")
    (dossier / "host.auth").write_text("", encoding="utf-8")
    (dossier / "blocklist").write_text("127.0.0.1 -1\n", encoding="utf-8")
    (dossier / "sourcetable").write_text(
        f"STR;{MONT};{MONT};RTCM 3.3;1005,1077;1;GPS;LOCAL;FRA;0;0;0;0;{MONT};none;N;N;0;\n",
        encoding="utf-8",
    )
    (dossier / "caster.yaml").write_text(
        f"""listen:
  - port: {p}
    ip: 127.0.0.1
    no_adm: true
host_auth_file: {dossier}/host.auth
blocklist_file: {dossier}/blocklist
source_auth_file: {dossier}/source.auth
sourcetable_file: {dossier}/sourcetable
access_log: {dossier}/access.log
log: {dossier}/caster.log
log_level: INFO
""",
        encoding="utf-8",
    )
    journal = (dossier / "caster.out").open("wb")
    proc = subprocess.Popen([str(binaire), "-c", str(dossier / "caster.yaml")], stdout=journal, stderr=journal)
    return proc, journal


def source(p, stop):
    sock = socket.create_connection(("127.0.0.1", p), timeout=3)
    sock.sendall(f"SOURCE {MDP} /{MONT}\r\nSource-Agent: interop\r\n\r\n".encode())
    reponse = lire_jusqua(sock, b"\r\n\r\n")
    if b"200" not in reponse.split(b"\r\n", 1)[0]:
        raise SystemExit(f"source refusée : {reponse[:80]!r}")
    while not stop.is_set():
        try:
            sock.sendall(RTCM)
        except OSError:
            break
        stop.wait(0.2)
    sock.close()


def client(p, requete, marque=RTCM, gga_s=0):
    with socket.create_connection(("127.0.0.1", p), timeout=3) as sock:
        sock.sendall(requete)
        if gga_s:
            if not lire_jusqua(sock, b"\r\n\r\n").startswith(b"ICY 200 OK\r\n"):
                return b""
            sock.sendall(gga())
            # Lire le flux pendant l'intervalle. Les anciennes trames ne doivent
            # pas suffire à valider la réception après la seconde GGA.
            lire_jusqua(sock, None, plafond=gga_s)
            sock.sendall(gga())
        return lire_jusqua(sock, marque)


def curl(p, version):
    if shutil.which("curl") is None:
        return "curl absent"
    args = ["curl", "-q", "--noproxy", "*", "-sS", "--include", "--max-time", "3", "-A", "NTRIP interop"]
    if version == 1:
        # curl traite la ligne de statut non HTTP de NTRIP 1 comme une réponse brute.
        args.extend(["--http1.0", "--http0.9"])
        statut = b"SOURCETABLE 200 OK"
    else:
        args.extend(["--http1.1", "-H", "Ntrip-Version: Ntrip/2.0"])
        statut = b"HTTP/1.1 200 OK"
    r = subprocess.run([*args, f"http://127.0.0.1:{p}/"], capture_output=True, timeout=5)
    tete, _, corps = r.stdout.partition(b"\r\n\r\n")
    if (r.returncode or tete.split(b"\r\n", 1)[0] != statut
            or not any(l.startswith(b"STR;TEST;") for l in corps.splitlines())
            or (version == 2 and b"Content-Type: gnss/sourcetable" not in tete)):
        raise SystemExit(f"curl NTRIP {version} en échec (code {r.returncode}, réponse {tete[:100]!r})")
    return f"{statut.decode()}, montage TEST présent"


def outil(nom, argv, sortie, duree):
    if shutil.which(nom) is None:
        return f"{nom} absent"
    env = {k: v for k, v in os.environ.items() if not k.lower().endswith("_proxy")}
    proc = subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
    time.sleep(duree)
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    donnees = sortie.read_bytes() if sortie.is_file() else b""
    resultat = "1005 et 1077 reçues" if RTCM in donnees else "paire RTCM absente"
    return f"{len(donnees)} octets, {resultat}"


def main():
    binaire = construire()
    p = port()
    stop = threading.Event()
    with tempfile.TemporaryDirectory(prefix="interop-clients-") as tmp:
        dossier = Path(tmp)
        proc, journal = demarrer(dossier, p, binaire)
        try:
            time.sleep(0.4)
            if proc.poll() is not None:
                raise SystemExit(f"caster arrêté tout de suite : {(dossier / 'caster.out').read_text(errors='replace')[-400:]}")
            fil = threading.Thread(target=source, args=(p, stop), daemon=True)
            fil.start()
            time.sleep(0.4)

            table = client(p, b"GET / HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n", b"STR;TEST")
            if not table.startswith(b"SOURCETABLE 200 OK\r\n") or b"STR;TEST" not in table:
                raise SystemExit(f"table des sources NTRIP 1 illisible : {table[:80]!r}")
            table2 = client(
                p,
                b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP interop\r\n\r\n",
                b"STR;TEST",
            )
            if not table2.startswith(b"HTTP/1.1 200 OK\r\n") or b"STR;TEST" not in table2:
                raise SystemExit(f"table des sources NTRIP 2 illisible : {table2[:80]!r}")

            flux = client(p, f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode())
            if not flux.startswith(b"ICY 200 OK\r\n") or RTCM not in flux:
                raise SystemExit("flux NTRIP 1 vide")
            flux2 = client(
                p,
                f"GET /{MONT} HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode(),
            )
            if not flux2.startswith(b"HTTP/1.1 200 OK\r\n") or RTCM not in flux2:
                raise SystemExit("flux NTRIP 2 vide")
            encore = client(p, f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode())
            if RTCM not in encore:
                raise SystemExit("reprise après coupure : flux vide")

            for cadence in (1, 10):
                recu = client(
                    p,
                    f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode(),
                    gga_s=cadence,
                )
                if RTCM not in recu:
                    raise SystemExit(f"GGA toutes les {cadence} s : flux coupé")
            if os.environ.get("INTEROP_GGA_60") == "1":
                recu = client(
                    p,
                    f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode(),
                    gga_s=60,
                )
                if RTCM not in recu:
                    raise SystemExit("GGA toutes les 60 s : flux coupé")
                print("GGA à 60 s vérifiée")

            sock = socket.create_connection(("127.0.0.1", p), timeout=3)
            sock.sendall(b"SOURCE mauvais /TEST\r\nSource-Agent: interop\r\n\r\n")
            refus = lire_jusqua(sock, b"\r\n")
            sock.close()
            if b"401" not in refus.split(b"\r\n", 1)[0] and b"Bad Password" not in refus:
                raise SystemExit(f"mot de passe de source accepté à tort : {refus[:80]!r}")

            sock = socket.create_connection(("127.0.0.1", p), timeout=3)
            sock.sendall(
                b"GET /TEST HTTP/1.0\r\nUser-Agent: NTRIP interop\r\nAuthorization: Basic YWRtaW46bWFtdmFpcw==\r\n\r\n"
            )
            client_mdp = lire_jusqua(sock, RTCM)
            sock.close()
            premiere = client_mdp.split(b"\r\n", 1)[0]
            if b"401" in premiere or RTCM not in client_mdp:
                raise SystemExit(
                    "un rover doit recevoir le flux sans identifiant valable : "
                    f"{client_mdp[:80]!r}"
                )

            print("caster : table, flux NTRIP 1 et 2, reprise, GGA 1 s et 10 s")
            print("rover servi sans identifiant valable ; source avec un mauvais mot de passe refusée")

            for version in (1, 2):
                print(f"curl NTRIP {version} :", curl(p, version))
            print(
                "str2str :",
                outil(
                    "str2str",
                    ["str2str", "-in", f"ntrip://{MONT}:{MDP}@127.0.0.1:{p}/{MONT}", "-out", f"file://{dossier / 'str2str.bin'}", "-p", "43.95", "4.81", "23", "-n", "1"],
                    dossier / "str2str.bin",
                    4,
                ),
            )
            print(
                "bnc :",
                outil(
                    "bnc",
                    [
                        "bnc", "--nw", "--conf", "/dev/null",
                        "--key", "ntripVersion", "2",
                        "--key", "mountPoints", f"//{MONT}:{MDP}@127.0.0.1:{p}/{MONT} RTCM_3 none FRA 43.95 4.81 no 2",
                        "--key", "rawOutFile", str(dossier / "bnc.raw"),
                    ],
                    dossier / "bnc.raw",
                    6,
                ),
            )
            if os.environ.get("INTEROP_EXIGER_STR2STR") == "1":
                sortie = dossier / "str2str.bin"
                if not sortie.is_file() or RTCM not in sortie.read_bytes():
                    raise SystemExit("str2str exigé, paire RTCM 1005 et 1077 absente")
        finally:
            stop.set()
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            journal.close()


if __name__ == "__main__":
    try:
        main()
    except SystemExit:
        raise
    except Exception as exc:
        print(f"échec : {exc}", file=sys.stderr)
        sys.exit(1)
