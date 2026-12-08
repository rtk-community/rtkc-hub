#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essai de charge (fumée) : N rovers et M sources sur 127.0.0.1, contre n'importe quel caster
qui lit la configuration de la famille rtkc (ce caster ou celui de référence).

    python3 -I tests/charge.py BINAIRE [--rovers 1000] [--sources 10] [--duree 10] [--port 24300]

Vérifie : chaque source acceptée, chaque rover accepté (200 OK), chaque rover reçoit tous les
octets de sa base dans l'ordre, aucune fermeture ; mesure la mémoire résidente (VmRSS) du caster
avant les rovers, avec eux, et le temps processeur consommé. Code de sortie 1 s'il y a une erreur.
Bibliothèque standard seulement ; pas en CI (durée) ; mesures dans CHANGELOG.md.
"""
import argparse
import os
import resource
import selectors
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

YAML = """listen:
  - port: {port}
    ip: 127.0.0.1
    queue_size: 4000
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
host_auth_file: host.auth
blocklist_file: blocklist
access_log: access.log
log: caster.log
log_level: INFO
idle_max_delay: 60
source_read_timeout: 60
"""


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(t, n, g):
    ch = bytearray(n)
    ch[0] = (t >> 4) & 0xFF
    ch[1] = ((t & 0xF) << 4) | (g & 0xF)
    for i in range(2, n):
        ch[i] = (g * 31 + i * 7) & 0xFF
    tr = bytes([0xD3, (n >> 8) & 3, n & 0xFF]) + bytes(ch)
    c = crc24q(tr)
    return tr + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def vmrss(pid):
    with open("/proc/%d/status" % pid) as f:
        for ligne in f:
            if ligne.startswith("VmRSS:"):
                return int(ligne.split()[1])
    return 0


def cpu(pid):
    with open("/proc/%d/stat" % pid) as f:
        champs = f.read().rsplit(")", 1)[1].split()
    return (int(champs[11]) + int(champs[12])) / os.sysconf("SC_CLK_TCK")


def lire_tete(s, delai=10):
    s.settimeout(delai)
    d = b""
    while b"\r\n\r\n" not in d:
        x = s.recv(4096)
        if not x:
            break
        d += x
    s.setblocking(False)
    tete, _, reste = d.partition(b"\r\n\r\n")
    return tete, reste


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("binaire")
    ap.add_argument("--rovers", type=int, default=1000)
    ap.add_argument("--sources", type=int, default=10)
    ap.add_argument("--duree", type=float, default=10.0)
    ap.add_argument("--port", type=int, default=24300)
    ap.add_argument("--taille", type=int, default=500, help="octets de charge par trame")
    ap.add_argument("--frequence", type=float, default=5.0, help="trames par seconde et par source")
    ap.add_argument("--lents", type=int, default=0,
                    help="rovers en plus qui ne lisent jamais : chacun doit être coupé (file bornée)")
    a = ap.parse_args()
    souple, dur = resource.getrlimit(resource.RLIMIT_NOFILE)
    voulu = min(dur, max(souple, 2 * (a.rovers + a.sources) + 200))
    resource.setrlimit(resource.RLIMIT_NOFILE, (voulu, dur))

    travail = tempfile.mkdtemp(prefix="caster-charge-")
    bases = ["BASE%02d" % k for k in range(a.sources)]
    with open(os.path.join(travail, "caster.yaml"), "w") as f:
        f.write(YAML.format(port=a.port))
    with open(os.path.join(travail, "sourcetable.dat"), "w") as f:
        for b in bases:
            f.write("STR;%s;x;RTCM 3.3;;2;GPS;C;FRA;46;2;0;0;C;none;B;N;0;\n" % b)
    with open(os.path.join(travail, "source.auth"), "w") as f:
        for b in bases:
            f.write("%s:%s:mdp-charge-%s\n" % (b, b.lower(), b.lower()))
    for nom in ("host.auth", "blocklist"):
        open(os.path.join(travail, nom), "w").close()
    sortie = open(os.path.join(travail, "sortie.txt"), "wb")
    proc = subprocess.Popen([os.path.abspath(a.binaire), "-c", os.path.join(travail, "caster.yaml")], cwd=travail,
                            stdout=sortie, stderr=subprocess.STDOUT)
    erreurs = []
    try:
        fin = time.monotonic() + 10
        while time.monotonic() < fin:
            try:
                socket.create_connection(("127.0.0.1", a.port), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.05)
        time.sleep(0.5)
        rss_vide = vmrss(proc.pid)
        sources = []
        for b in bases:
            s = socket.create_connection(("127.0.0.1", a.port), timeout=5)
            s.sendall(("SOURCE mdp-charge-%s /%s\r\n\r\n" % (b.lower(), b)).encode())
            tete, _ = lire_tete(s)
            if tete != b"ICY 200 OK":
                erreurs.append("source %s : %r" % (b, tete))
            sources.append(s)
        time.sleep(0.3)
        rss_sources = vmrss(proc.pid)
        cpu0 = cpu(proc.pid)
        t0 = time.monotonic()
        sel = selectors.DefaultSelector()
        rovers = []
        for k in range(a.rovers):
            b = bases[k % len(bases)]
            try:
                r = socket.create_connection(("127.0.0.1", a.port), timeout=10)
                r.sendall(("GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" % b).encode())
                rovers.append([r, k % len(bases), b"", False])
            except OSError as e:
                erreurs.append("rover %d : connexion %s" % (k, e))
        for v in rovers:
            try:
                tete, reste = lire_tete(v[0])
            except OSError as e:
                erreurs.append("rover : en-têtes %s" % e)
                v[3] = True
                continue
            if not tete.startswith(b"HTTP/1.1 200 OK"):
                erreurs.append("rover : %r" % tete[:40])
                v[3] = True
            v[2] = reste
            sel.register(v[0], selectors.EVENT_READ, v)
        connexion_s = time.monotonic() - t0
        lents = []
        for k in range(a.lents):
            r = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            r.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
            r.connect(("127.0.0.1", a.port))
            r.sendall(("GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" % bases[k % len(bases)]).encode())
            lents.append(r)
        time.sleep(0.5)
        # Flux : chaque source envoie `frequence` trames par seconde pendant `duree` secondes.
        attendu = [b""] * len(bases)
        pas = 1.0 / a.frequence
        prochain = time.monotonic()
        fin = prochain + a.duree
        n = 0
        while time.monotonic() < fin or prochain <= fin:
            if time.monotonic() >= prochain and prochain <= fin:
                for i, s in enumerate(sources):
                    t = trame(1077, a.taille, n)
                    s.sendall(t)
                    attendu[i] += t
                n += 1
                prochain += pas
            for cle, _ in sel.select(timeout=0.005):
                v = cle.data
                try:
                    d = v[0].recv(262144)
                except BlockingIOError:
                    continue
                except OSError:
                    d = b""
                if not d:
                    sel.unregister(v[0])
                    v[3] = True
                    erreurs.append("rover fermé par le caster")
                    continue
                v[2] += d
            if time.monotonic() > fin + 5:
                break
        # Laisser arriver la fin.
        fin2 = time.monotonic() + 5
        while time.monotonic() < fin2 and any(len(v[2]) < len(attendu[v[1]]) for v in rovers if not v[3]):
            for cle, _ in sel.select(timeout=0.05):
                v = cle.data
                try:
                    d = v[0].recv(262144)
                except BlockingIOError:
                    continue
                except OSError:
                    d = b""
                if not d:
                    sel.unregister(v[0])
                    v[3] = True
                    continue
                v[2] += d
        rss_rovers = vmrss(proc.pid)
        cpu1 = cpu(proc.pid)
        # Rovers lents : le caster doit les avoir coupés (RST ou fin, après les octets en attente).
        coupes = 0
        for r in lents:
            r.setblocking(False)
            try:
                while True:
                    d = r.recv(1 << 20)
                    if not d:
                        coupes += 1
                        break
            except BlockingIOError:
                pass
            except OSError:
                coupes += 1
            r.close()
        if coupes != len(lents):
            erreurs.append("%d rover(s) lent(s) non coupé(s) sur %d" % (len(lents) - coupes, len(lents)))
        incomplets = sum(1 for v in rovers if v[2] != attendu[v[1]])
        if incomplets:
            erreurs.append("%d rover(s) sans tous les octets attendus" % incomplets)
        for v in rovers:
            v[0].close()
        for s in sources:
            s.close()
        octets = sum(len(x) for x in attendu) * (a.rovers // max(1, len(bases)))
        print("caster        : %s" % a.binaire)
        print("rovers        : %d acceptés sur %d (connexion de tous : %.2f s)" % (
            sum(1 for v in rovers if not v[3]), a.rovers, connexion_s))
        print("sources       : %d, %d trames de %d octets chacune (%.1f/s)" % (len(sources), n, a.taille + 6, a.frequence))
        print("octets relayés: %d" % octets)
        print("RSS           : vide %d Kio, avec sources %d Kio, avec rovers %d Kio" % (rss_vide, rss_sources, rss_rovers))
        print("RSS par rover : %.2f Kio" % ((rss_rovers - rss_sources) / max(1, a.rovers + a.lents)))
        if lents:
            print("rovers lents  : %d coupés sur %d" % (coupes, len(lents)))
        print("processeur    : %.2f s pendant l'essai" % (cpu1 - cpu0))
        print("erreurs       : %d" % len(erreurs))
        for e in erreurs[:10]:
            print("  ", e)
    finally:
        if proc.poll() is None:
            proc.send_signal(signal.SIGTERM)
            try:
                proc.wait(20)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        sortie.close()
        shutil.rmtree(travail, ignore_errors=True)
    sys.exit(1 if erreurs else 0)


if __name__ == "__main__":
    main()
