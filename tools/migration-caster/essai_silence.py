#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Moteur VBS figé, repli sur la base et reprise. Les deux délais du relais restent indépendants."""
from contextlib import ExitStack
import os
from pathlib import Path
import select
import signal
import socket
import subprocess
import sys
import time

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(racine / "tests"))
import service as s

trame = s.msm_essai(1077, False, station=5)
port = s.PORT_VBS


def requete(ecoute):
    client, _ = ecoute.accept()
    try:
        donnees, etat = s.lire(client, 3, jusqua=b"\r\n\r\n")
        assert etat == "OK" and donnees.startswith(b"GET "), "requête amont absente"
        return client
    except BaseException:
        client.close()
        raise


def moteur(fd):
    with socket.socket(fileno=fd) as ecoute:
        ecoute.settimeout(20)
        with requete(ecoute) as premier:
            premier.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + trame)
            os.kill(os.getpid(), signal.SIGSTOP)
            assert s.lire(premier, 2)[1] == "EOF", "ancienne connexion VBS encore en service"
        with requete(ecoute) as second:
            second.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + trame)
            assert s.lire(second, 5)[1] == "EOF"


def verifier_vbs():
    with s.ecoute_vbs() as ecoute, ExitStack() as pile:
        base, position = s.base2_vbs(port)
        pile.enter_context(base)
        fd = ecoute.fileno()
        enfant = subprocess.Popen([sys.executable, "-I", __file__, str(racine), str(fd)], pass_fds=(fd,))
        try:
            with s.rover_vbs_cas(port, 46.0) as rover:
                assert s.lire(rover, 3, n=len(trame)) == (trame, "OK")
                debut = time.monotonic()
                etat = os.waitid(os.P_PID, enfant.pid, os.WSTOPPED | os.WEXITED | os.WNOWAIT)
                assert etat.si_code == os.CLD_STOPPED and etat.si_status == signal.SIGSTOP
                donnees, etat = s.lire(rover, 13, n=len(position))
                duree = time.monotonic() - debut
                assert (donnees, etat) == (position, "OK"), f"aucun repli après {duree:.3f} s"
                assert 9.5 <= duree <= 13, f"délai VBS {duree:.3f} s"
                observation = s.msm_essai(1077, False, station=7)
                base.sendall(observation)
                assert s.lire(rover, 2, n=len(observation)) == (observation, "OK")
                enfant.send_signal(signal.SIGCONT)
                with s.rover_vbs_cas(port, 46.0) as nouveau:
                    assert s.lire(nouveau, 3, n=len(trame)) == (trame, "OK")
                assert enfant.wait(5) == 0
                print(f"VBS figé, repli en {duree:.3f} s, base reçue et nouveau rover servi après reprise")
        finally:
            if enfant.poll() is None:
                enfant.send_signal(signal.SIGCONT)
                enfant.terminate()
                try:
                    enfant.wait(5)
                except subprocess.TimeoutExpired:
                    enfant.kill()
                    enfant.wait()


def main():
    config = f"""listen:
  - port: {port}
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
idle_max_delay: 120
source_read_timeout: 120
vbs:
  - host: 127.0.0.1
    port: {port + 1}
    vbs_min_km: 13
    vbs_max_km: 60
    vbs_mountpoint: VBS
relay:
"""
    with ExitStack() as pile:
        ecoutes = []
        for nom in ("ENTETE", "FLUX"):
            ecoute = pile.enter_context(socket.socket())
            ecoute.bind(("127.0.0.1", 0))
            ecoute.listen()
            ecoute.settimeout(8)
            ecoutes.append(ecoute)
            config += f"""  - host: 127.0.0.1
    port: {ecoute.getsockname()[1]}
    mountpoint: AMONT
    local_mountpoint: {nom}
"""

        def jouer(travail, proc):
            debut = time.monotonic()
            entete, flux = [pile.enter_context(requete(e)) for e in ecoutes]
            flux.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + trame)
            verifier_vbs()
            assert s.attendre_journal(travail, "ntripcli read timeout")
            attendus = {entete: "relay ENTETE: ntripcli read timeout",
                        flux: "relay FLUX: upstream silent for 60 s"}
            while attendus:
                prets, _, _ = select.select(list(attendus), [], [], max(0, debut + 65 - time.monotonic()))
                assert prets, f"relais encore ouverts après 65 s, {list(attendus.values())}"
                for client in prets:
                    motif = attendus.pop(client)
                    duree = time.monotonic() - debut
                    assert 58 <= duree <= 65, f"{motif} après {duree:.3f} s"
                    assert s.lire(client, 1)[1] == "EOF", motif
                    assert s.attendre_journal(travail, motif), motif
                    print(f"{motif} après {duree:.3f} s")
            assert proc.poll() is None

        fichiers = [("caster.yaml", config), ("sourcetable.dat", s.SOURCETABLE), ("source.auth", s.AUTH)]
        s.executer(str(racine / "build/test/caster"), [], "silence", fichiers, port, jouer, [])
        assert not s.echecs


if __name__ == "__main__":
    if len(sys.argv) == 3:
        moteur(int(sys.argv[2]))
    else:
        main()
