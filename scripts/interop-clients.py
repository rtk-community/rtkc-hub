#!/usr/bin/env python3
"""Clients NTRIP du marché contre le caster du dépôt, en boucle locale.

Rien n'écoute ailleurs que sur 127.0.0.1. Le montage NEAR n'est pas ici :
il est servi par le hub, et scripts/e2e.sh le couvre déjà.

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
CASTER = ROOT / "c_port" / "caster" / "caster" / "caster"
MDP = "local-test-only"
MONT = "TEST"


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
    while marque not in data and time.monotonic() < fin:
        try:
            bloc = sock.recv(4096)
        except socket.timeout:
            continue
        if not bloc:
            break
        data += bloc
    return data


def construire():
    if CASTER.is_file():
        return
    subprocess.run(
        ["make", "-C", str(CASTER.parent), "-j", str(os.cpu_count() or 2), "caster"],
        check=True,
    )


def demarrer(dossier, p):
    (dossier / "source.auth").write_text(f"{MONT}:{MONT}:{MDP}\n", encoding="utf-8")
    (dossier / "host.auth").write_text("", encoding="utf-8")
    (dossier / "blocklist").write_text("127.0.0.1 -1\n", encoding="utf-8")
    (dossier / "sourcetable").write_text(
        f"STR;{MONT};{MONT};RTCM 3;1077;0;GPS;LOCAL;FRA;43.95;4.81;0;0;{MONT};none;N;N;0;\nENDSOURCETABLE\n",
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
    proc = subprocess.Popen([str(CASTER), "-c", str(dossier / "caster.yaml")], stdout=journal, stderr=journal)
    return proc, journal


def source(p, stop):
    sock = socket.create_connection(("127.0.0.1", p), timeout=3)
    sock.sendall(f"SOURCE {MDP} /{MONT}\r\nSource-Agent: interop\r\n\r\n".encode())
    reponse = lire_jusqua(sock, b"\r\n\r\n")
    if b"200" not in reponse.split(b"\r\n", 1)[0]:
        raise SystemExit(f"source refusée : {reponse[:80]!r}")
    while not stop.is_set():
        try:
            sock.sendall(b"INTEROP-RTCM")
        except OSError:
            break
        stop.wait(0.2)
    sock.close()


def client(p, requete, marque=b"INTEROP-RTCM", gga_s=0):
    sock = socket.create_connection(("127.0.0.1", p), timeout=3)
    sock.sendall(requete)
    if gga_s:
        time.sleep(gga_s)
        sock.sendall(gga())
    data = lire_jusqua(sock, marque, plafond=max(3.0, gga_s + 2))
    sock.close()
    return data


def curl(args):
    if shutil.which("curl") is None:
        return "curl absent"
    r = subprocess.run(args, capture_output=True, timeout=20)
    tete = (r.stdout or r.stderr)[:180]
    return f"code {r.returncode} : {tete!r}"


def outil(nom, argv, sortie, duree):
    if shutil.which(nom) is None:
        return f"{nom} absent"
    proc = subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(duree)
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
    n = sortie.stat().st_size if sortie.is_file() else 0
    return f"{n} octets"


def main():
    construire()
    p = port()
    stop = threading.Event()
    with tempfile.TemporaryDirectory(prefix="interop-clients-") as tmp:
        dossier = Path(tmp)
        proc, journal = demarrer(dossier, p)
        try:
            time.sleep(0.4)
            if proc.poll() is not None:
                raise SystemExit(f"caster arrêté tout de suite : {(dossier / 'caster.out').read_text(errors='replace')[-400:]}")
            fil = threading.Thread(target=source, args=(p, stop), daemon=True)
            fil.start()
            time.sleep(0.4)

            table = client(p, b"GET / HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n", b"STR;TEST")
            if b"STR;TEST" not in table:
                raise SystemExit(f"table des sources NTRIP 1 illisible : {table[:80]!r}")
            table2 = client(
                p,
                b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP interop\r\n\r\n",
                b"STR;TEST",
            )
            if b"STR;TEST" not in table2:
                raise SystemExit(f"table des sources NTRIP 2 illisible : {table2[:80]!r}")

            flux = client(p, f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode())
            if b"INTEROP-RTCM" not in flux:
                raise SystemExit("flux NTRIP 1 vide")
            flux2 = client(
                p,
                f"GET /{MONT} HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode(),
            )
            if b"INTEROP-RTCM" not in flux2:
                raise SystemExit("flux NTRIP 2 vide")
            encore = client(p, f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode())
            if b"INTEROP-RTCM" not in encore:
                raise SystemExit("reprise après coupure : flux vide")

            for cadence in (1, 10):
                recu = client(
                    p,
                    f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode(),
                    gga_s=cadence,
                )
                if b"INTEROP-RTCM" not in recu:
                    raise SystemExit(f"GGA toutes les {cadence} s : flux coupé")
            if os.environ.get("INTEROP_GGA_60") == "1":
                recu = client(
                    p,
                    f"GET /{MONT} HTTP/1.0\r\nUser-Agent: NTRIP interop\r\n\r\n".encode(),
                    gga_s=60,
                )
                if b"INTEROP-RTCM" not in recu:
                    raise SystemExit("GGA toutes les 60 s : flux coupé")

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
            client_mdp = lire_jusqua(sock, b"INTEROP-RTCM")
            sock.close()
            premiere = client_mdp.split(b"\r\n", 1)[0]
            if b"401" in premiere or b"INTEROP-RTCM" not in client_mdp:
                raise SystemExit(
                    "un rover doit recevoir le flux sans identifiant valable : "
                    f"{client_mdp[:80]!r}"
                )

            print("caster : table, flux NTRIP 1 et 2, reprise, GGA 1 s et 10 s")
            print("rover servi sans identifiant valable ; source avec un mauvais mot de passe refusée")

            print("curl NTRIP 1 :", curl(["curl", "-sS", "-D", "-", "--http1.0", "--max-time", "3", "-o", str(dossier / "c1"), f"http://127.0.0.1:{p}/"]))
            print(
                "curl NTRIP 2 :",
                curl(["curl", "-sS", "-D", "-", "-H", "Ntrip-Version: Ntrip/2.0", "--max-time", "3", "-o", str(dossier / "c2"), f"http://127.0.0.1:{p}/"]),
            )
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
                if not (dossier / "str2str.bin").is_file() or (dossier / "str2str.bin").stat().st_size == 0:
                    raise SystemExit("str2str exigé et n'a rien reçu")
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
