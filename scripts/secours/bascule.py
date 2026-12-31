#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Client NTRIP local à deux abonnements chauds. Profil BASE1, GPS MSM4 ou MSM7."""
import argparse
import asyncio
from collections import deque
from contextlib import asynccontextmanager
from dataclasses import dataclass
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
TOURS = 3
CADENCES = (1, 2, 5, 10, 20)
AGE_MAX_MS = 150


@dataclass(frozen=True)
class Profil:
    hz: int = 20
    msm: int = 7
    station: int = 23

    def __post_init__(self):
        if (type(self.hz) is not int or self.hz not in CADENCES or self.msm not in (4, 7)
                or type(self.station) is not int or not 0 <= self.station <= 4095):
            raise ValueError("profil RTCM invalide")

    @property
    def silence(self):
        # La cadence influe sur le silence normal, jamais sur l'âge admis à l'arrivée.
        return (1000 // self.hz + 100) / 1000

    @property
    def garde(self):
        return max(0.600, 1 / self.hz + 0.350)


DEFAUT = Profil()


def heure_gps():
    # Horloge du profil local uniquement. Décalage GPS - UTC fixé à 18 s.
    return (time.time_ns() // 1000000 - 315964800000 + 18000) % SEMAINE


def ecart(a, b):
    return (a - b + SEMAINE // 2) % SEMAINE - SEMAINE // 2


def epoque(trame, profil=DEFAUT):
    """Un seul message complet par époque. Un fragment ne fait pas voter."""
    if (len(trame) < 28 or trame[0] != 0xd3
            or int.from_bytes(trame[1:3], "big") != len(trame) - 6
            or len(trame) > 1029 or crc24q(trame)):
        return None
    charge = trame[3:-3]
    bits = int.from_bytes(charge, "big")

    def champ(i, n):
        return (bits >> (len(charge) * 8 - i - n)) & ((1 << n) - 1)

    if champ(0, 12) != 1070 + profil.msm or champ(12, 12) != profil.station or champ(54, 1):
        return None
    tow = champ(24, 30)
    ns = champ(73, 64).bit_count()
    masque = ns * champ(137, 32).bit_count()
    if masque > 64 or 169 + masque > len(charge) * 8:
        return None
    nc = champ(169, masque).bit_count()
    sat, cellule = (36, 80) if profil.msm == 7 else (18, 48)
    taille = 169 + masque + sat * ns + cellule * nc
    if tow < SEMAINE and nc and len(charge) == (taille + 7) // 8:
        return tow
    return None


class Lien:
    def __init__(self, profil):
        self.profil = profil
        self.dernier = None
        self.recu = None
        self.ouvert = False
        self.serie = 0
        self.debut = None
        self.historique = deque(maxlen=32)
        self.sortie = None

    def frais(self, maintenant):
        return (self.ouvert and self.recu is not None
                and 0 <= maintenant - self.recu <= self.profil.silence)

    def confirmer(self, tow, maintenant, trame):
        # Compter les arrivées distinctes, pas les réveils de la minuterie.
        if not self.serie or not self.frais(maintenant):
            self.serie = 0
            self.debut = maintenant
        self.serie += 1
        self.dernier, self.recu = tow, maintenant
        self.historique.append(trame)

    def stable(self, maintenant):
        return (self.frais(maintenant) and self.serie >= TOURS
                and self.recu - self.debut >= (TOURS - 1) * PERIODE - 1e-6)

    def fermer(self):
        if self.sortie is not None:
            self.sortie.close()
            self.sortie = None
        self.ouvert = False
        self.recu = None
        self.serie = 0
        self.historique.clear()


class Arbitre:
    """Un vote par paire de connexions. Les événements du générateur lui sont inconnus."""

    def __init__(self, livrer, signaler, profil=DEFAUT):
        self.livrer = livrer
        self.signaler = signaler
        self.profil = profil
        self.liens = [[Lien(profil), Lien(profil)] for _ in range(TEMOINS)]
        self.reserves = [deque(maxlen=32) for _ in self.liens]
        self.emises = [None] * TEMOINS
        self.livrees = [deque(maxlen=2) for _ in self.liens]
        self.recuperees = [0] * TEMOINS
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
            self.livrees[i].append(trame)

    def _prequalifie(self, i, b, maintenant, gps):
        """À basse cadence, deux copies déjà livrées attestent la progression de B."""
        if self.profil.hz > 5 or len(self.livrees[i]) != 2 or not b.stable(maintenant):
            return False
        pas = 1000 // self.profil.hz
        return (list(b.historique)[-3:-1] == list(self.livrees[i])
                and abs(ecart(b.dernier, self.emises[i]) - pas) <= pas // 4
                and -20 <= ecart(gps, b.dernier) <= 350)

    def _completer(self, i, maintenant, gps, avant=None):
        """Réparer une seule liaison sans promouvoir le secours ni emprunter une autre sortie."""
        secours = self.liens[i][1 - self.actif]
        if not secours.frais(maintenant):
            return
        for arrivee, tow, trame in self.reserves[i]:
            if self.emises[i] is not None and ecart(tow, self.emises[i]) <= 0:
                continue
            # Laisser arriver la copie normale. Si elle a déjà dépassé l'époque,
            # la seule chance de réparer dans l'ordre est avant son émission.
            if avant is None:
                if maintenant - arrivee < PERIODE / 2:
                    continue
            elif ecart(avant, tow) <= 0:
                continue
            if not -20 <= ecart(gps, tow) <= AGE_MAX_MS:
                continue
            if all(p[self.actif].frais(maintenant) and trame in p[self.actif].historique
                   for j, p in enumerate(self.liens) if j != i):
                self._livrer(i, tow, trame)
                self.recuperees[i] += 1

    def recevoir(self, i, cote, trame, maintenant, gps):
        lien = self.liens[i][cote]
        tow = epoque(trame, self.profil)
        if (not lien.ouvert or tow is None or not -20 <= ecart(gps, tow) <= AGE_MAX_MS
                or (lien.dernier is not None and ecart(tow, lien.dernier) <= 0)):
            return False
        lien.confirmer(tow, maintenant, trame)
        if cote == self.actif:
            self._completer(i, maintenant, gps, avant=tow)
            self._livrer(i, tow, trame)
        else:
            self.reserves[i].append((maintenant, tow, trame))
        return True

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
                    if (maintenant - arrivee <= self.profil.garde
                            and -20 <= ecart(gps, tow) <= self.profil.garde * 1000):
                        self._livrer(i, tow, trame)
            tampon.clear()

    def deplacer(self, cible, maintenant, gps):
        """Maintenance ou retour sur demande explicite, trois chemins à jour exigés."""
        if (cible not in (0, 1) or cible == self.actif
                or any(not paire[cible].stable(maintenant)
                       or not -20 <= ecart(gps, paire[cible].dernier) <= self.profil.silence * 1000
                       or (self.emises[i] is not None and ecart(paire[cible].dernier, self.emises[i]) < 0)
                       for i, paire in enumerate(self.liens))):
            self.signaler("refus", 0)
            return False
        self._choisir(cible, "maintenance" if cible else "retour", TEMOINS, maintenant, gps)
        return True

    def sonder(self, maintenant, gps):
        if self.dernier_tour is not None and maintenant - self.dernier_tour < PERIODE - 1e-6:
            return
        if self.dernier_tour is not None and maintenant - self.dernier_tour > 3 * PERIODE:
            self.series = [0] * TEMOINS
            self.sans_service = 0
        self.dernier_tour = maintenant
        voix = bons = 0
        for i, (a, b) in enumerate(self.liens):
            self._completer(i, maintenant, gps)
            bons += self.liens[i][self.actif].frais(maintenant)
            if (self.actif or a.frais(maintenant) or not b.frais(maintenant)
                    or not -20 <= ecart(gps, b.dernier) <= self.profil.silence * 1000
                    or (self.emises[i] is not None and ecart(b.dernier, self.emises[i]) <= 0)):
                self.series[i] = 0
                continue
            if not self.series[i]:
                self.debuts[i] = b.dernier
            self.series[i] += 1
            if self.series[i] >= TOURS and (ecart(b.dernier, self.debuts[i]) > 0
                                           or self._prequalifie(i, b, maintenant, gps)):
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
        try:
            async with asyncio.timeout(1):
                lecteur, sortie = await asyncio.open_connection("127.0.0.1", port, limit=4096)
                lien.sortie = sortie
                sortie.write(f"GET /BASE1 HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n"
                             "Ntrip-Version: Ntrip/2.0\r\n\r\n".encode("ascii"))
                await sortie.drain()
                en_tete = await lecteur.readuntil(b"\r\n\r\n")
                if (en_tete.split(b"\r\n", 1)[0].split()[:2] != [b"HTTP/1.1", b"200"]
                        or b"\ntransfer-encoding:" in en_tete.lower()):
                    raise ValueError("réponse NTRIP hors profil")
            lien.ouvert = True
            while True:
                async with asyncio.timeout(max(1, 2 * arbitre.profil.silence)):
                    trame = await lire_trame(lecteur)
                try:
                    if arbitre.recevoir(i, cote, trame, time.monotonic(), heure_gps()):
                        attente = 0.05
                except (OSError, ValueError) as exc:
                    raise RuntimeError("sortie locale indisponible") from exc
        except (OSError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, ValueError):
            pass
        finally:
            if cote == 1 or lien.recu is not None:
                arbitre.series[i] = 0
            lien.fermer()
        await asyncio.sleep(random.uniform(attente, 1.5 * attente))
        attente = min(1.0, attente * 2)


@asynccontextmanager
async def suivre(ports, livrer, signaler, profil=DEFAUT):
    if (len(ports) != 2 or ports[0] == ports[1]
            or any(type(p) is not int or not 1 <= p <= 65535 for p in ports)):
        raise ValueError("deux ports locaux distincts attendus")
    arbitre = Arbitre(livrer, signaler, profil)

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


async def client(ports, profil=DEFAUT):
    # La première paire alimente le consommateur local. Deux autres servent de témoins.
    fd = sys.stdout.fileno()
    os.set_blocking(fd, False)

    def livrer(i, trame):
        if i == 0 and os.write(fd, trame) != len(trame):
            raise RuntimeError("écriture locale incomplète")

    def signaler(etat, voix):
        print(etat, voix, file=sys.stderr, flush=True)

    async with suivre(ports, livrer, signaler, profil) as arbitre:
        boucle = asyncio.get_running_loop()

        def demande(cible):
            arbitre.deplacer(cible, time.monotonic(), heure_gps())

        def bilan():
            print("actif", "AB"[arbitre.actif], "récupérées", *arbitre.recuperees,
                  "dégradé", int(arbitre.degrade), file=sys.stderr, flush=True)

        boucle.add_signal_handler(signal.SIGHUP, bilan)
        boucle.add_signal_handler(signal.SIGUSR1, demande, 1)
        boucle.add_signal_handler(signal.SIGUSR2, demande, 0)
        try:
            await asyncio.Event().wait()
        finally:
            boucle.remove_signal_handler(signal.SIGHUP)
            boucle.remove_signal_handler(signal.SIGUSR1)
            boucle.remove_signal_handler(signal.SIGUSR2)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ports", nargs=2, type=int, help="ports locaux du principal puis du secours")
    parser.add_argument("--hz", type=int, choices=CADENCES, default=20)
    parser.add_argument("--msm", type=int, choices=(4, 7), default=7)
    parser.add_argument("--station", type=int, default=23, help="identifiant RTCM de 0 à 4095")
    args = parser.parse_args()
    try:
        asyncio.run(client(args.ports, Profil(args.hz, args.msm, args.station)))
    except ValueError as exc:
        parser.error(str(exc))
    except KeyboardInterrupt:
        pass
