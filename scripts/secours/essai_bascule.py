#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérifier ce que trois consommateurs lisent pendant une panne, sur la boucle locale."""
import argparse
import asyncio
import contextlib
from io import BytesIO
import json
from pathlib import Path
import socket
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bascule
from deux_casters import exiger, noeud, observation
from temoin import comparer, lire

PAS = 0.050
AVANT, FIN = 12, 40
CAS = ("arret", "silence", "rejeu", "secours_fige", "double_silence", "maintenance")


def ms(duree):
    return round(1000 * duree, 3)


class Rover:
    """Consommateur distinct du vote. Une seule sortie RTCM pendant tout l'essai."""

    def __init__(self, pile):
        sortie, entree = socket.socketpair()
        self.sortie = pile.enter_context(sortie)
        self.entree = pile.enter_context(entree)
        sortie.setblocking(False)
        entree.setblocking(False)
        self.octets = bytearray()
        self.instants = []

    async def lire_sortie(self):
        boucle = asyncio.get_running_loop()
        while bloc := await boucle.sock_recv(self.entree, 4096):
            self.octets.extend(bloc)
            self.instants.extend([time.monotonic()] * len(bloc))
            exiger(len(self.octets) <= 65536, "sortie excessive")

    def mesurer(self, reference, envois):
        qualite, lus = lire(BytesIO(self.octets))
        controle = comparer(reference, lus)
        manquantes = [r for r, trame in enumerate(reference, 1) if trame not in lus]
        resultat = dict(attendues=len(reference), recues=len(lus), perdues=manquantes,
                        doublons=controle["doublons_excedentaires_au_rover"],
                        hors_ordre=controle["hors_ordre_fifo"], ajouts=controle["ajouts_inedits"],
                        octets_inattendus=qualite["octets_hors_trames"],
                        crc=qualite["candidats_crc_incorrect"])
        if (not lus or resultat["octets_inattendus"] or resultat["ajouts"]
                or resultat["doublons"] or resultat["hors_ordre"]):
            return dict(resultat, erreur="capture non conforme")
        temps = {}
        position = 0
        for trame in lus:
            position += len(trame)
            temps[reference.index(trame) + 1] = self.instants[position - 1]
        intervalles = [b - a for a, b in zip(list(temps.values()), list(temps.values())[1:])]
        apres = next((r for r in temps if r > AVANT), None)
        if not apres or AVANT not in temps:
            return dict(resultat, erreur="mesure incomplète à la panne")
        return dict(resultat, premiere_apres=apres, trou_panne_ms=ms(temps[apres] - temps[AVANT]),
                    trou_max_ms=ms(max(intervalles)),
                    attente_max_ms=ms(max(t - envois[r - 1] for r, t in temps.items())))


async def injecter(s, cas, primaire, a, b, operateur=None):
    """Horloge indépendante des lectures, sans pause pour attendre la décision."""
    boucle = asyncio.get_running_loop()
    a.setblocking(False)
    b.setblocking(False)
    reference, envois = [], []
    depart = time.monotonic()
    for rang in range(1, FIN + 1):
        await asyncio.sleep(max(0, depart + (rang - 1) * PAS - time.monotonic()))
        trame = observation(s, bascule.heure_gps())
        envois.append(time.monotonic())
        reference.append(trame)
        if operateur and rang in (AVANT + 1, 34):
            cible = int(rang == AVANT + 1)
            exiger(operateur.deplacer(cible, time.monotonic(), bascule.heure_gps()),
                   "déplacement planifié refusé")
        if cas == "arret" and rang == AVANT + 1:
            primaire.kill()
        if cas == "double_silence" and AVANT < rang <= 20:
            continue
        ancienne = reference[AVANT - 1] if rang > AVANT else trame
        secours = ancienne if cas == "secours_fige" and AVANT < rang <= 20 else trame
        await boucle.sock_sendall(b, secours)
        if (rang <= AVANT or (rang > 30 and cas != "arret") or cas == "double_silence"
                or (cas == "maintenance" and rang > 20)):
            await boucle.sock_sendall(a, trame)
        elif cas == "rejeu":
            await boucle.sock_sendall(a, ancienne)
    exiger(len(set(reference)) == FIN, "horodatage d'essai non unique")
    return reference, envois


async def scenario(s, binaire, cas):
    ports = (s.PORT + 7, s.PORT + 8)
    evenements = []

    def signaler(etat, voix):
        evenements.append((time.monotonic(), etat, voix))

    with contextlib.ExitStack() as pile:
        primaire, a = pile.enter_context(noeud(s, binaire, ports[0]))
        secondaire, b = pile.enter_context(noeud(s, binaire, ports[1]))
        rovers = [Rover(pile) for _ in range(bascule.TEMOINS)]

        def livrer(i, trame):
            # Une sortie bloquée ou fermée rend la mesure invalide.
            rovers[i].sortie.sendall(trame)

        async with asyncio.TaskGroup() as groupe:
            for rover in rovers:
                groupe.create_task(rover.lire_sortie())
            try:
                async with bascule.suivre(ports, livrer, signaler) as arbitre:
                    async with asyncio.timeout(3):
                        while not all(lien.ouvert for paire in arbitre.liens for lien in paire):
                            await asyncio.sleep(0.005)
                    manuel = arbitre if cas == "maintenance" else None
                    reference, envois = await injecter(s, cas, primaire, a, b, manuel)
                    # Laisser passer d'éventuels doublons et les dernières lectures.
                    await asyncio.sleep(0.100)
                    exiger(secondaire.poll() is None, "arrêt du secours")
                    exiger((primaire.poll() is None) == (cas != "arret"), "état du principal")
            finally:
                for rover in rovers:
                    rover.sortie.close()

    bilan = [r.mesurer(reference, envois) for r in rovers]
    incidents = [dict(etat=etat, voix=voix, apres_injection_ms=ms(t - envois[AVANT]))
                 for t, etat, voix in evenements if t >= envois[AVANT]]
    decisions = [e for e in incidents if e["etat"] == "bascule"]
    communes = cas in ("secours_fige", "double_silence")
    pertes = list(range(AVANT + 1, 21)) if communes else []
    attendu = int(cas not in ("double_silence", "maintenance"))
    ok = len(decisions) == attendu and arbitre.actif == attendu
    if cas == "maintenance":
        ok &= [e["etat"] for e in incidents] == ["maintenance", "retour"]
    if communes:
        ok &= [e["etat"] for e in incidents if e["etat"] != "bascule"] == ["degrade", "reprise"]
        ok &= all(e["apres_injection_ms"] >= ms(envois[20] - envois[AVANT]) for e in decisions)
    for r in bilan:
        ok &= ("erreur" not in r and r["perdues"] == pertes
               and r["recues"] == FIN - len(pertes)
               and r["premiere_apres"] == AVANT + 1 + len(pertes)
               and not any(r[k] for k in ("crc", "ajouts", "doublons", "hors_ordre", "octets_inattendus")))
    return dict(cas=cas, conforme=ok, absences_injectees=pertes, evenements=incidents, rovers=bilan,
                intervalle_envoi_max_ms=ms(max(b - a for a, b in zip(envois, envois[1:]))))


async def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("preparation", type=Path)
    parser.add_argument("--cas", choices=CAS)
    args = parser.parse_args()
    base = args.preparation.resolve()
    sys.path.insert(0, str(base / "tests"))
    import service as s

    resultats = []
    for cas in ([args.cas] if args.cas else CAS):
        async with asyncio.timeout(12):
            resultats.append(await scenario(s, base / "build/test/caster", cas))
    ok = all(c["conforme"] for c in resultats)
    print(json.dumps(dict(conforme=ok, scenarios=resultats), ensure_ascii=False))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
