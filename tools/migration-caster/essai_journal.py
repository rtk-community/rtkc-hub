#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Le journal plein ne doit pas retarder une correction. Une source et un lecteur sur la boucle locale."""
import os
from pathlib import Path
import re
import select
import subprocess
import sys
import tempfile
import time

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(racine / "tests"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import service as s
from essai_continuite import source, client


def vider(fd):
    lu = bytearray()
    while select.select([fd], [], [], 0)[0]:
        lu.extend(os.read(fd, 65536))
    return bytes(lu)


def remplir(fd):
    # Le dernier bloc passe à un octet pour ne laisser aucune place à une ligne courte.
    for bloc in (b"x" * 4096, b"x"):
        while True:
            try:
                os.write(fd, bloc)
            except BlockingIOError:
                break


def relayer(base, rover, envoi, attendu):
    base.sendall(envoi)
    lu, etat = s.lire(rover, 1, n=len(attendu))
    if etat != "OK" or lu != attendu:
        raise AssertionError(f"diffusion bloquée ou altérée, {len(lu)}/{len(attendu)} octets, {etat}")


def jouer(proc, fd):
    bonne = s.trame(1033, 18)
    hors_liste = s.trame(1012, 18)
    rejetee = hors_liste[:-1] + bytes([hors_liste[-1] ^ 1])
    with source(1) as base, client("NEAR4") as rover:
        # Le filtre exclut le type 1012. Chaque CRC faux fait écrire une ligne de diagnostic.
        relayer(base, rover, bonne * 201 + rejetee + bonne, bonne * 202)
        avant = s.lire_jusqua(fd, b"bad checksum!", 3)
        assert b"bad checksum!" in avant, "le journal témoin doit être lisible"
        remplir(fd)
        try:
            for _ in range(9):
                relayer(base, rover, rejetee + bonne, bonne)
        finally:
            bouchon = vider(fd)
        assert bouchon and not bouchon.strip(b"x"), "le journal est resté plein"
        relayer(base, rover, rejetee + bonne, bonne)
        apres = s.lire_jusqua(fd, b"bad checksum!", 3)
        assert b"bad checksum!" in apres, "la ligne de reprise manque"
        assert re.findall(rb"Log: (\d+) lines lost", apres) == [b"9"], "décompte des neuf lignes perdues"
        assert avant.count(b"packets sent, current one") == 1, "seule la première trame annonce le flux"
        assert proc.poll() is None
        print("Neuf trames reçues pendant le blocage, neuf lignes perdues, reprise vérifiée.", flush=True)
    # La synthèse d'une minute doit inclure aussi les sources déjà parties.
    suite = s.lire_jusqua(fd, b"RTCM: minute", 70)
    suite += vider(fd)
    assert b"RTCM: minute, 223 packets with subscribers, 212 deliveries" in suite, "bilan de la minute"
    assert b"lines lost" not in suite, "pertes annoncées deux fois"
    assert b"Unregistered livesource" in suite, "le journal de départ doit rester présent"
    print("Bilan unique, 223 paquets dont 11 filtrés, 212 remises au total.")


def main():
    with tempfile.TemporaryDirectory() as dossier:
        tube = Path(dossier) / "journal.fifo"
        os.mkfifo(tube)
        fd = os.open(tube, os.O_RDWR | os.O_NONBLOCK)
        try:
            config = s.config_filtre(s.FILTRE_NEAR4).replace("log: caster.log", "log: journal.fifo")
            fichiers = [("caster.yaml", config), ("sourcetable.dat", s.SOURCETABLE_FILTRE), ("source.auth", s.AUTH)]
            proc = s.lancer(str(racine / "build/test/caster"), [], dossier, fichiers, s.PORT + 3)
            try:
                assert proc.poll() is None, "démarrage du caster"
                jouer(proc, fd)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                try:
                    proc.wait(5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                    raise
                finally:
                    proc.sortie.close()
            assert proc.returncode == 0, "arrêt propre"
        finally:
            os.close(fd)


if __name__ == "__main__":
    main()
