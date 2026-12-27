#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Observe le RTCM brut lu à la sortie d'un client rover. Aucun accès NTRIP ici."""
import argparse
from collections import Counter, deque
import json
import os
from pathlib import Path
import queue
import re
import selectors
import subprocess
import sys
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from temoin import crc24q

SEMAINE = 604800000
FENETRE = 5
RETARD = 3


def ecart(a, b):
    return (a - b + SEMAINE // 2) % SEMAINE - SEMAINE // 2


def gps(unix, decalage):
    return (round(unix * 1000) - 315964800000 + decalage * 1000) % SEMAINE


def msm(bloc, decalage):
    """MSM4 à 7 avec observations, temps ramené à la semaine GPS."""
    if len(bloc) < 22:
        return None
    bits = int.from_bytes(bloc, 'big')

    def lire(i, taille):
        return bits >> (8 * len(bloc) - i - taille) & ((1 << taille) - 1)

    systeme, mode = divmod(lire(0, 12), 10)
    if not 107 <= systeme <= 112 or not 4 <= mode <= 7:
        return None
    ns = lire(73, 64).bit_count()
    masque = ns * lire(137, 32).bit_count()
    if not 1 <= masque <= 64 or 169 + masque > len(bloc) * 8:
        return None
    nc = lire(169, masque).bit_count()
    taille = 169 + masque + ns * (36 if mode in (5, 7) else 18) + nc * (48, 63, 65, 80)[mode - 4]
    if not nc or (taille + 7) // 8 != len(bloc):
        return None
    t = lire(24, 30)
    if systeme == 108:
        jour, ms = divmod(t, 1 << 27)
        if jour > 6 or ms >= 86400000:
            return None
        t = (jour * 86400000 + ms - 10800000 + decalage * 1000) % SEMAINE
    elif t >= SEMAINE:
        return None
    elif systeme == 112:
        t = (t + 14000) % SEMAINE
    return lire(12, 12), t, bool(lire(54, 1))


class Flux:
    def __init__(self, station, decalage):
        self.station, self.decalage = station, decalage
        self.buf = bytearray()
        self.ouvert = None
        self.erreurs = Counter()

    def lire(self, bloc):
        self.buf.extend(bloc)
        i = 0
        while i < len(self.buf):
            debut = self.buf.find(b'\xd3', i)
            if debut < 0:
                i = len(self.buf)
                break
            i = debut
            if len(self.buf) - i < 3:
                break
            if self.buf[i + 1] & 252:
                i += 1
                continue
            fin = i + 6 + (self.buf[i + 1] << 8) + self.buf[i + 2]
            if fin > len(self.buf):
                break
            if crc24q(self.buf[i:fin]):
                self.erreurs['crc'] += 1
                i += 1
                continue
            obs = msm(self.buf[i + 3:fin - 3], self.decalage)
            i = fin
            if obs is None:
                continue
            station, t, suite = obs
            if station != self.station:
                self.erreurs['station'] += 1
                continue
            if self.ouvert is not None and t != self.ouvert:
                self.erreurs['incompletes'] += 1
            self.ouvert = t if suite else None
            if not suite:
                yield t
        del self.buf[:i]


class Temoin:
    """Les compteurs de transport et la cadence GPS sont deux mesures distinctes."""
    def __init__(self, station, hz, decalage=18, reference=False):
        self.pas = 1000 // hz
        self.decalage = decalage
        self.flux = [Flux(station, decalage), Flux(station, decalage)]
        self.reference = reference
        self.attente = {}
        self.traites = {}
        self.vues = {}
        self.dernier = self.progression = self.octets = self.valide = None
        self.precedent = self.premier = None
        self.c = Counter()

    def recevoir(self, bloc, now, unix, amont=False):
        if not amont:
            self.octets = now
        for t in self.flux[int(amont)].lire(bloc):
            retard = ecart(gps(unix, self.decalage), t)
            if amont:
                if -250 <= retard <= RETARD * 1000 and t not in self.traites:
                    self.attente.setdefault(t, now)
                continue
            self.valide = now
            if t == self.precedent:
                self.c['repetitions'] += 1
            self.precedent = t
            if not -250 <= retard <= RETARD * 1000:
                self.c['hors_delai'] += 1
                continue
            self.vues[t] = now
            if self.dernier is not None:
                dt = ecart(t, self.dernier)
                if dt <= 0:
                    self.c['inversions' if dt < 0 else 'doublons'] += 1
                    continue
                n = (dt + self.pas // 2) // self.pas
                if n < 1 or abs(dt - n * self.pas) > self.pas / 4:
                    self.c['incertaine'] += 1
                else:
                    self.c['lacunes'] += n - 1
                self.c['intervalle_ms'] = max(self.c['intervalle_ms'], round((now - self.progression) * 1000))
            self.progression, self.dernier = now, t
            if self.premier is None:
                self.premier = int(unix * 1000)
            self.c['recues'] += 1

    def cloturer(self, now):
        c, self.c = self.c, Counter()
        c.update(self.flux[0].erreurs)
        for f in self.flux:
            f.erreurs.clear()
        # Comparer des identités d'époque, après le délai d'arrivée. Une inversion
        # dans ce délai n'est pas comptée comme une perte de transport.
        comparees = pertes = 0
        for t, date in list(self.attente.items()):
            if now - date >= RETARD:
                comparees += 1
                pertes += t not in self.vues
                self.traites[t] = now
                del self.attente[t]
        self.traites = {t: d for t, d in self.traites.items() if now - d <= 2 * RETARD}
        self.vues = {t: d for t, d in self.vues.items() if now - d <= 2 * RETARD + FENETRE}
        seuil = max(1.0, 2.5 * self.pas / 1000)
        progression = self.progression is not None and now - self.progression <= seuil
        if self.octets is None or now - self.octets > seuil:
            etat = 'silence'
        elif not progression:
            if self.valide is None or now - self.valide > seuil:
                etat = 'invalide'
            else:
                etat = 'fige' if c['repetitions'] else 'retard'
        elif pertes or c['lacunes'] or c['intervalle_ms'] > seuil * 1000:
            etat = 'pertes'
        elif any(c[k] for k in ('crc', 'station', 'incompletes', 'inversions', 'incertaine', 'hors_delai')):
            etat = 'degrade'
        else:
            etat = 'ok'
        return dict(etat=etat, premier_ms=self.premier, comparees=comparees,
                    pertes=pertes if comparees else None, reference=self.reference,
                    lacunes=None if c['incertaine'] or not c['recues'] else c['lacunes'],
                    **{k: c[k] for k in ('recues', 'intervalle_ms', 'doublons', 'inversions',
                                         'crc', 'incompletes', 'station', 'hors_delai', 'repetitions')})


def enregistrer(point, role, t, bilan):
    # L'environnement libpq appartient au service local. Aucun secret en argument.
    sql = "SELECT vigie_deposer(:'mp', :'role', :'t'::bigint, :'b'::jsonb);"
    subprocess.run(['psql', '-Xqw', '-v', 'ON_ERROR_STOP=1', '-v', 'mp=' + point,
                    '-v', 'role=' + role, '-v', 't=' + str(t), '-v', 'b=' + json.dumps(bilan)],
                   input=sql, text=True, check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=4)


def lire_flux(args, file):
    temoin = Temoin(args.station, args.hz, args.gps_utc, args.reference_fd is not None)
    with selectors.DefaultSelector() as sel:
        sel.register(0, selectors.EVENT_READ, False)
        if args.reference_fd is not None:
            sel.register(args.reference_fd, selectors.EVENT_READ, True)
        # Aligner sur les multiples de cinq secondes UTC. Ne jamais extrapoler
        # les fenêtres partielles au démarrage ou après une suspension.
        fin = (int(time.time()) // FENETRE + 1) * FENETRE
        debut = time.monotonic()
        while True:
            prets = sel.select(max(0, min(1, fin - time.time())))
            now, unix = time.monotonic(), time.time()
            if unix >= fin or unix < fin - FENETRE - .5:
                bilan = temoin.cloturer(now)
                if abs(now - debut - FENETRE) <= .25 and 0 <= unix - fin <= .25:
                    try:
                        file.put_nowait((fin - FENETRE, bilan))
                    except queue.Full:
                        print('Stockage en retard, fenêtre non mesurée.', file=sys.stderr)
                elif abs(now - debut - FENETRE) > .25 and now - debut > FENETRE:
                    temoin = Temoin(args.station, args.hz, args.gps_utc, args.reference_fd is not None)
                fin = (int(unix) // FENETRE + 1) * FENETRE
                debut = now
            for cle, _ in prets:
                bloc = os.read(cle.fd, 16384)
                if bloc:
                    temoin.recevoir(bloc, now, unix, cle.data)
                elif cle.data:
                    sel.unregister(cle.fd)
                else:
                    return


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--point', required=True)
    p.add_argument('--station', required=True, type=int)
    p.add_argument('--hz', required=True, type=int, choices=(1, 2, 5, 10, 20))
    p.add_argument('--gps-utc', type=int, default=18)
    p.add_argument('--role', choices=('principal', 'secours'), default='principal')
    p.add_argument('--reference-fd', type=int)
    p.add_argument('--postgres', action='store_true', help='déposer les mesures dans PostgreSQL')
    args = p.parse_args()
    if (not re.fullmatch(r'[A-Za-z0-9_.-]{1,100}', args.point) or not 0 <= args.station <= 4095
            or not 0 <= args.gps_utc <= 60 or (args.reference_fd is not None and args.reference_fd < 3)):
        p.error('point, station, décalage GPS ou descripteur non valide')
    file = queue.Queue(maxsize=3)

    def sortir():
        while (item := file.get()) is not None:
            t, bilan = item
            if not args.postgres:
                print(json.dumps(dict(debut=t, **bilan)), flush=True)
                continue
            try:
                enregistrer(args.point, args.role, t, bilan)
            except (OSError, subprocess.SubprocessError):
                print('Dépôt impossible, fenêtre non mesurée.', file=sys.stderr)

    travail = threading.Thread(target=sortir)
    travail.start()
    try:
        lire_flux(args, file)
    finally:
        file.put(None)
        travail.join()


if __name__ == '__main__':
    main()
