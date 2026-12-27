#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Client NTRIP local à deux abonnements chauds. Profil d'essai BASE1, GPS MSM7."""
import argparse
import asyncio
from collections import deque
from contextlib import asynccontextmanager
import os
from pathlib import Path
import random
import signal
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "temoin_rtcm"))
from temoin import crc24q

SEMAINE = 604800000
TEMOINS = 3
PERIODE = 0.050
FRAIS = 0.150
GARDE = 0.600
TOURS = 3


def heure_gps():
    # Horloge du profil local uniquement. Décalage GPS - UTC fixé à 18 s.
    return (time.time_ns() // 1000000 - 315964800000 + 18000) % SEMAINE


def ecart(a, b):
    return (a - b + SEMAINE // 2) % SEMAINE - SEMAINE // 2


def epoque(trame):
    """Un seul message complet par époque. Un fragment ne fait pas voter."""
    if (len(trame) < 28 or trame[0] != 0xd3
            or int.from_bytes(trame[1:3], "big") != len(trame) - 6
            or len(trame) > 1029 or crc24q(trame)):
        return None
    charge = trame[3:-3]
    bits = int.from_bytes(charge, "big")

    def champ(i, n):
        return (bits >> (len(charge) * 8 - i - n)) & ((1 << n) - 1)

    if champ(0, 12) != 1077 or champ(12, 12) != 23 or champ(54, 1):
        return None
    tow = champ(24, 30)
    ns = champ(73, 64).bit_count()
    masque = ns * champ(137, 32).bit_count()
    if masque > 64 or 169 + masque > len(charge) * 8:
        return None
    nc = champ(169, masque).bit_count()
    taille = 169 + masque + 36 * ns + 80 * nc
    if tow < SEMAINE and nc and len(charge) == (taille + 7) // 8:
        return tow
    return None


class Lien:
    def __init__(self):
        self.dernier = None
        self.recu = None
        self.ouvert = False
        self.serie = 0
        self.debut = None

    def frais(self, maintenant):
        return self.ouvert and self.recu is not None and maintenant - self.recu <= FRAIS

    def confirmer(self, tow, maintenant):
        # Compter les arrivées distinctes, pas les réveils de la minuterie.
        if not self.serie or not self.frais(maintenant):
            self.serie = 0
            self.debut = maintenant
        self.serie += 1
        self.dernier, self.recu = tow, maintenant

    def stable(self, maintenant):
        return (self.frais(maintenant) and self.serie >= TOURS
                and self.recu - self.debut >= (TOURS - 1) * PERIODE - 1e-6)

    def fermer(self):
        self.ouvert = False
        self.recu = None
        self.serie = 0


class Arbitre:
    """Un vote par paire de connexions. Les événements du générateur lui sont inconnus."""

    def __init__(self, livrer, signaler):
        self.livrer = livrer
        self.signaler = signaler
        self.liens = [[Lien(), Lien()] for _ in range(TEMOINS)]
        self.reserves = [deque(maxlen=32) for _ in self.liens]
        self.emises = [None] * TEMOINS
        self.series = [0] * TEMOINS
        self.debuts = [None] * TEMOINS
        self.actif = 0
        self.sans_service = 0
        self.degrade = False
        self.dernier_tour = None

    def _livrer(self, i, tow, trame):
        if self.emises[i] is None or ecart(tow, self.emises[i]) > 0:
            self.livrer(i, trame)
            self.emises[i] = tow

    def recevoir(self, i, cote, trame, maintenant, gps):
        lien = self.liens[i][cote]
        tow = epoque(trame)
        if (tow is None or not -20 <= ecart(gps, tow) <= 150
                or (lien.dernier is not None and ecart(tow, lien.dernier) <= 0)):
            return
        lien.confirmer(tow, maintenant)
        if cote == self.actif:
            self._livrer(i, tow, trame)
        else:
            self.reserves[i].append((maintenant, tow, trame))

    def _choisir(self, cible, motif, voix, maintenant, gps):
        # Une décision commune, mais chaque client reçoit ses propres octets.
        self.actif = cible
        self.signaler(motif, voix)
        self.series = [0] * TEMOINS
        for i, tampon in enumerate(self.reserves):
            # Un nouveau retour exige des preuves recueillies après le déplacement.
            self.liens[i][1 - cible].serie = 0
            if self.liens[i][cible].frais(maintenant):
                for arrivee, tow, trame in tampon:
                    if maintenant - arrivee <= GARDE and -20 <= ecart(gps, tow) <= GARDE * 1000:
                        self._livrer(i, tow, trame)
            tampon.clear()

    def deplacer(self, cible, maintenant, gps):
        """Maintenance ou retour sur demande explicite, trois chemins à jour exigés."""
        if (cible not in (0, 1) or cible == self.actif
                or any(not paire[cible].stable(maintenant)
                       or not -20 <= ecart(gps, paire[cible].dernier) <= 150
                       or (self.emises[i] is not None and ecart(paire[cible].dernier, self.emises[i]) < 0)
                       for i, paire in enumerate(self.liens))):
            self.signaler("refus", 0)
            return False
        self._choisir(cible, "maintenance" if cible else "retour", TEMOINS, maintenant, gps)
        return True

    def sonder(self, maintenant, gps):
        if self.dernier_tour is not None and maintenant - self.dernier_tour < PERIODE - 1e-6:
            return
        if self.dernier_tour is not None and maintenant - self.dernier_tour > FRAIS:
            self.series = [0] * TEMOINS
            self.sans_service = 0
        self.dernier_tour = maintenant
        voix = bons = 0
        for i, (a, b) in enumerate(self.liens):
            bons += self.liens[i][self.actif].frais(maintenant)
            if (self.actif or a.frais(maintenant) or not b.frais(maintenant)
                    or not -20 <= ecart(gps, b.dernier) <= 150
                    or (self.emises[i] is not None and ecart(b.dernier, self.emises[i]) <= 0)):
                self.series[i] = 0
                continue
            if not self.series[i]:
                self.debuts[i] = b.dernier
            self.series[i] += 1
            if self.series[i] >= TOURS and ecart(b.dernier, self.debuts[i]) > 0:
                voix += 1
        if voix >= 2:
            self._choisir(1, "bascule", voix, maintenant, gps)
            bons = voix
        self.sans_service = 0 if bons >= 2 else self.sans_service + 1
        if self.sans_service >= TOURS and not self.degrade:
            self.degrade = True
            self.signaler("degrade", bons)
        elif bons >= 2 and self.degrade:
            self.degrade = False
            self.signaler("reprise", bons)


async def lire_trame(lecteur):
    entete = await lecteur.readexactly(3)
    if entete[0] != 0xd3 or entete[1] & 0xfc:
        raise ValueError("cadre RTCM invalide")
    return entete + await lecteur.readexactly(int.from_bytes(entete[1:], "big") + 3)


async def abonnement(arbitre, i, cote, port):
    lien = arbitre.liens[i][cote]
    attente = 0.05
    while True:
        sortie = None
        try:
            async with asyncio.timeout(1):
                lecteur, sortie = await asyncio.open_connection("127.0.0.1", port, limit=4096)
                sortie.write(f"GET /BASE1 HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n"
                             "Ntrip-Version: Ntrip/2.0\r\n\r\n".encode("ascii"))
                await sortie.drain()
                en_tete = await lecteur.readuntil(b"\r\n\r\n")
                if (en_tete.split(b"\r\n", 1)[0].split()[:2] != [b"HTTP/1.1", b"200"]
                        or b"\ntransfer-encoding:" in en_tete.lower()):
                    raise ValueError("réponse NTRIP hors profil")
            lien.ouvert = True
            while True:
                async with asyncio.timeout(1):
                    trame = await lire_trame(lecteur)
                try:
                    arbitre.recevoir(i, cote, trame, time.monotonic(), heure_gps())
                except (OSError, ValueError) as exc:
                    raise RuntimeError("sortie locale indisponible") from exc
                attente = 0.05
        except (OSError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, ValueError):
            pass
        finally:
            if cote == 1 or lien.recu is not None:
                arbitre.series[i] = 0
            lien.fermer()
            if sortie:
                sortie.close()
        await asyncio.sleep(random.uniform(attente, 1.5 * attente))
        attente = min(1.0, attente * 2)


@asynccontextmanager
async def suivre(ports, livrer, signaler):
    if (len(ports) != 2 or ports[0] == ports[1]
            or any(type(p) is not int or not 1 <= p <= 65535 for p in ports)):
        raise ValueError("deux ports locaux distincts attendus")
    arbitre = Arbitre(livrer, signaler)

    async def surveiller():
        while True:
            await asyncio.sleep(PERIODE)
            arbitre.sonder(time.monotonic(), heure_gps())

    async with asyncio.TaskGroup() as groupe:
        taches = [groupe.create_task(abonnement(arbitre, i, cote, port))
                  for i in range(TEMOINS) for cote, port in enumerate(ports)]
        taches.append(groupe.create_task(surveiller()))
        try:
            yield arbitre
        finally:
            for tache in taches:
                tache.cancel()


async def client(ports):
    # La première paire alimente le consommateur local. Deux autres servent de témoins.
    fd = sys.stdout.fileno()
    os.set_blocking(fd, False)

    def livrer(i, trame):
        if i == 0 and os.write(fd, trame) != len(trame):
            raise RuntimeError("écriture locale incomplète")

    def signaler(etat, voix):
        print(etat, voix, file=sys.stderr, flush=True)

    async with suivre(ports, livrer, signaler) as arbitre:
        boucle = asyncio.get_running_loop()
        def demande(cible):
            arbitre.deplacer(cible, time.monotonic(), heure_gps())
        boucle.add_signal_handler(signal.SIGUSR1, demande, 1)
        boucle.add_signal_handler(signal.SIGUSR2, demande, 0)
        try:
            await asyncio.Event().wait()
        finally:
            boucle.remove_signal_handler(signal.SIGUSR1)
            boucle.remove_signal_handler(signal.SIGUSR2)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ports", nargs=2, type=int, help="ports locaux du principal puis du secours")
    try:
        asyncio.run(client(parser.parse_args().ports))
    except KeyboardInterrupt:
        pass
