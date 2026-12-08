#!/usr/bin/env python3
"""Banc réseau du service gnss-vrs (lot 3b), sur 127.0.0.1 seulement.

Lance le service Rust (gnss-vrs-ref, même source que crates/gnss-vrs/src/bin/gnss-vrs.rs) et le
service C (build/gnss-vrs), en mode `ecoute` (mémoire vide) et `simule` (triangle simulé), puis
joue les mêmes échanges contre les deux : octets reçus et fin de connexion (fin normale,
connexion réinitialisée) doivent être identiques. Les sorties d'erreur des deux services sont
comparées à la fin, le numéro de port mis à part.

    reseau.py REF C [PREFIXE_C...]
"""

import os
import re
import shutil
import signal
import stat
import tempfile
import socket
import subprocess
import sys
import time

REF, CBIN = sys.argv[1], sys.argv[2]
PREFIXE = sys.argv[3:]


def port_libre():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def lancer(cmd, mode, port, env=None, options=()):
    p = subprocess.Popen(cmd + [mode, f"127.0.0.1:{port}", *options], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
    fin = time.time() + 120
    while time.time() < fin:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            break
        except OSError:
            if p.poll() is not None:
                raise RuntimeError(f"{cmd} {mode} : arrêté")
            time.sleep(0.05)
    # La connexion d'essai n'a rien envoyé : le service répond au bout de 2 s (lecture vide).
    time.sleep(2.5)
    return p


def gga(lat, lon, alt=150.0):
    def dm(v, w):
        a = abs(v)
        d = int(a)
        return f"{d:0{w}d}{(a - d) * 60:07.4f}"

    corps = (
        f"GPGGA,120000.00,{dm(lat, 2)},{'N' if lat >= 0 else 'S'},{dm(lon, 3)},{'E' if lon >= 0 else 'W'},"
        f"1,12,0.7,{alt:.1f},M,0.0,M,,"
    )
    cs = 0
    for c in corps.encode():
        cs ^= c
    return f"${corps}*{cs:02X}\r\n".encode()


def echange(port, etapes, delai_max=5.0):
    """Joue des étapes ('envoi', octets) / ('pause', s) / ('fin_ecriture',) ; rend les octets reçus
    et la façon dont la connexion s'est terminée."""
    s = socket.create_connection(("127.0.0.1", port), timeout=delai_max)
    recu = b""
    for e in etapes:
        if e[0] == "envoi":
            s.sendall(e[1])
        elif e[0] == "pause":
            time.sleep(e[1])
        elif e[0] == "fin_ecriture":
            s.shutdown(socket.SHUT_WR)
    fin = "eof"
    s.settimeout(delai_max)
    try:
        while True:
            b = s.recv(65536)
            if not b:
                break
            recu += b
    except ConnectionResetError:
        fin = "reset"
    except socket.timeout:
        fin = "délai"
    s.close()
    return recu, fin


def scenarios(lat, lon):
    lat, lon = float(lat), float(lon)
    req = lambda chemin, v2=False, gga_=b"": (
        f"GET {chemin} HTTP/1.1\r\nUser-Agent: NTRIP banc\r\n".encode()
        + (b"Ntrip-Version: Ntrip/2.0\r\n" if v2 else b"")
        + b"\r\n"
        + gga_
    )
    point = f"/{lat:.6f}/{lon:.6f}/150"
    return [
        ("table-v1", [("envoi", b"GET / HTTP/1.0\r\nUser-Agent: NTRIP x\r\n\r\n")]),
        ("table-v2", [("envoi", req("/", True))]),
        ("chemin", [("envoi", req("/a/b"))]),
        ("chemin-v2", [("envoi", req("/91/0/0", True))]),
        ("point-v1", [("envoi", req(point))]),
        ("point-v2", [("envoi", req(point, True))]),
        ("point-gga-meme-tuile", [("envoi", req(point)), ("pause", 0.08), ("envoi", gga(lat + 0.001, lon))]),
        ("point-gga-autre-tuile", [("envoi", req(point, True)), ("pause", 0.08), ("envoi", gga(lat + 0.06, lon - 0.02))]),
        ("point-gga-dehors", [("envoi", req(point)), ("pause", 0.08), ("envoi", gga(lat + 2.0, lon))]),
        ("point-suite-illisible", [("envoi", req(point)), ("pause", 0.08), ("envoi", b"pas une GGA\r\n")]),
        ("point-fin-ecriture", [("envoi", req(point)), ("fin_ecriture",)]),
        ("dehors", [("envoi", req("/45.0/5.0/100", True))]),
        ("gga-dans-requete", [("envoi", req("/10/20/30", True, gga(lat, lon + 0.01)))]),
        ("silence", [("pause", 0.0)]),
        ("entete-partiel", [("envoi", b"GET /43.5/1.5/100 HTTP/1.1\r\n"), ("fin_ecriture",)]),
        ("trop-long", [("envoi", b"A" * 9000)]),
        ("lent", [("envoi", b"GET "), ("pause", 0.3), ("envoi", point.encode()), ("pause", 0.3), ("envoi", b" HTTP/1.1\r\n\r\n")]),
        ("utf8-invalide", [("envoi", b"GET /\xff\xfe/1 HTTP/1.1\r\n\r\n")]),
        ("deux-requetes", [("envoi", req(point) + req("/", True))]),
    ]


# ---- Lot B : état du moteur (--etat-service, contrat 22) -----------------------------------------
def normaliser_etat(b):
    """Heures du PC et charge mesurée remplacées : seules elles dépendent de la machine."""
    b = re.sub(rb'"demarre_le":"[^"]*"', b'"demarre_le":"T"', b)
    b = re.sub(rb'"ecrit_le":"[^"]*"', b'"ecrit_le":"T"', b)
    b = re.sub(rb'"cpu_ms_par_s":[^,}]*', b'"cpu_ms_par_s":C', b)
    b = re.sub(rb'"memoire_mio":[^,}]*', b'"memoire_mio":M', b)
    return b


def attendre_fichier(chemin, apres=0.0, delai=30.0):
    fin = time.time() + delai
    while time.time() < fin:
        try:
            if os.stat(chemin).st_mtime > apres:
                return True
        except FileNotFoundError:
            pass
        time.sleep(0.05)
    return False


def banc_etat():
    """Rust et C avec --etat-service : fichiers d'état (normalisés), droits 0640, aucun fichier
    provisoire laissé, sorties d'erreur ; puis les erreurs d'options et d'écriture."""
    n = ecarts = 0
    racine = tempfile.mkdtemp(prefix="gv-banc-etat-")
    try:
        for mode in ("simule", "ecoute"):
            res = {}
            for cle, cmd in (("Rust", [REF]), ("C", PREFIXE + [CBIN])):
                d = os.path.join(racine, mode, "d")
                shutil.rmtree(d, ignore_errors=True)
                os.makedirs(d)
                f = os.path.join(d, "etat.json")
                port = port_libre()
                ancien = os.umask(0o077)
                try:
                    p = lancer(cmd, mode, port, options=("--etat-service", f, "--etat-cadence-s", "2"))
                finally:
                    os.umask(ancien)
                ok = attendre_fichier(f)
                premier = open(f, "rb").read() if ok else b""
                droits = stat.S_IMODE(os.stat(f).st_mode) if ok else None
                # Des rovers servis entre deux écritures : ils ne restent inscrits que le temps de
                # leur connexion (200 ms au plus sans GGA), l'état écrit ensuite n'en a plus.
                for k in range(3):
                    echange(port, [("envoi", f"GET /{43.6 - 0.02 * k:.6f}/{1.437:.6f}/150 HTTP/1.1\r\n\r\n".encode())])
                t0 = os.stat(f).st_mtime if ok else 0
                ok2 = attendre_fichier(f, t0, 10)
                second = open(f, "rb").read() if ok2 else b""
                restes = sorted(x for x in os.listdir(d) if x != "etat.json")
                p.send_signal(signal.SIGTERM)
                _, err = p.communicate(timeout=30)
                err = err.decode("utf-8", "replace").replace(str(port), "PORT").replace(d, "DOSSIER")
                res[cle] = (normaliser_etat(premier), normaliser_etat(second), droits, restes, err)
            n += 1
            if res["Rust"] != res["C"]:
                ecarts += 1
                print(f"ÉCART état/{mode}")
                for cle in ("Rust", "C"):
                    print(f"--- {cle}", res[cle][2], res[cle][3])
                    print(res[cle][0][:600])
                    print(res[cle][1][:600])
                    print(res[cle][4])
            elif not res["C"][0] or res["C"][2] != 0o640 or res["C"][3]:
                ecarts += 1
                print(f"ÉCART état/{mode} : fichier absent, droits {res['C'][2]} ou provisoires {res['C'][3]}")
        # Options refusées, et dossier absent (l'erreur n'est dite qu'une fois).
        cas = [
            ["--etat-cadence-s", "5"],
            ["--etat-service", "x.json", "--etat-cadence-s", "1"],
            ["--etat-service", "x.json", "--etat-cadence-s", "61"],
            ["--etat-service", "x.json", "--etat-cadence-s", "+7x"],
            ["--etat-service"],
            ["--inconnue", "v"],
            ["--etat-service", "", "--etat-cadence-s", "3"],
        ]
        for opts in cas:
            r = [subprocess.run(cmd + ["simule", "127.0.0.1:1", *opts], capture_output=True, timeout=60) for cmd in ([REF], PREFIXE + [CBIN])]
            n += 1
            if (r[0].returncode, r[0].stdout, r[0].stderr) != (r[1].returncode, r[1].stdout, r[1].stderr):
                ecarts += 1
                print(f"ÉCART état/options {opts} : Rust {r[0].returncode} {r[0].stderr!r} ; C {r[1].returncode} {r[1].stderr!r}")
        res = {}
        for cle, cmd in (("Rust", [REF]), ("C", PREFIXE + [CBIN])):
            port = port_libre()
            f = os.path.join(racine, "absent", "etat.json")
            p = lancer(cmd, "ecoute", port, options=("--etat-service", f, "--etat-cadence-s", "2"))
            time.sleep(3.5)
            p.send_signal(signal.SIGTERM)
            _, err = p.communicate(timeout=30)
            res[cle] = err.decode("utf-8", "replace").replace(str(port), "PORT")
        n += 1
        if res["Rust"] != res["C"]:
            ecarts += 1
            print(f"ÉCART état/dossier-absent\n--- Rust\n{res['Rust']}\n--- C\n{res['C']}")
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    return n, ecarts


def main():
    ecarts = 0
    n = 0
    journaux = {}
    for mode in ("simule", "ecoute"):
        pr, pc = port_libre(), port_libre()
        sr = lancer([REF], mode, pr)
        sc = lancer(PREFIXE + [CBIN], mode, pc)
        lat, lon = 43.6 - 2.0 / 111.2, 1.4 + 3.0 / 80.6  # près du rover de démonstration
        for nom, etapes in scenarios(lat, lon):
            a = echange(pr, etapes)
            b = echange(pc, etapes)
            n += 1
            if a != b:
                ecarts += 1
                print(f"ÉCART {mode}/{nom} : Rust {len(a[0])} octets, {a[1]} ; C {len(b[0])} octets, {b[1]}")
                print("   Rust", a[0][:300])
                print("   C   ", b[0][:300])
        # Deux connexions entrelacées : la première attend pendant que la seconde est servie.
        s1 = []
        for port in (pr, pc):
            c1 = socket.create_connection(("127.0.0.1", port))
            c1.sendall(b"GET /43.5")
            r2 = echange(port, [("envoi", b"GET / HTTP/1.0\r\n\r\n")])
            c1.sendall(b"/1.5/100 HTTP/1.1\r\n\r\n")
            c1.settimeout(5)
            r1 = b""
            while True:
                x = c1.recv(65536)
                if not x:
                    break
                r1 += x
            c1.close()
            s1.append((r1, r2))
        n += 1
        if s1[0] != s1[1]:
            ecarts += 1
            print(f"ÉCART {mode}/entrelacées")
        for p, port, cle in ((sr, pr, "Rust"), (sc, pc, "C")):
            p.send_signal(signal.SIGTERM)
            _, err = p.communicate(timeout=30)
            journaux.setdefault(mode, {})[cle] = err.decode("utf-8", "replace").replace(str(port), "PORT")
        n += 1
        if journaux[mode]["Rust"] != journaux[mode]["C"]:
            ecarts += 1
            print(f"ÉCART {mode} : sortie d'erreur\n--- Rust\n{journaux[mode]['Rust']}\n--- C\n{journaux[mode]['C']}")
    ne, ee = banc_etat()
    n += ne
    ecarts += ee
    print(f"banc réseau : {n} échanges comparés (Rust/C, 127.0.0.1), {ecarts} écarts")
    sys.exit(1 if ecarts else 0)


if __name__ == "__main__":
    main()
