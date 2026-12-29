#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Date d'un journal de rover déposé pour un calcul PPK (src/ppk_date.c, src/routes_rover_ppk.c), de bout
en bout. Écart voulu du hub C : le hub Rust place toujours le journal dans la semaine la plus proche
d'aujourd'hui, sans le dire.

Le hub C (assainisseurs) sur une base vide jetable, 127.0.0.1 seulement. Pour chaque journal, l'archive
de la base contient la bonne semaine et ses voisines passées, avec le ciel réel de chacune (décalé de
4 minutes par jour) : une erreur de semaine y trouve des mesures et rendrait des positions fausses.
Journaux de 1, 2, 5 et 10 jours, autour de minuit et du changement de semaine ; avec éphémérides, sans
(date donnée, ou non) ; toute position rendue est contrôlée : époque et distance au point simulé.

Lancé par « make essai-ppk-date » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import csv
import io
import json
import math
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
import essai_ppk_file as ppk  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

DB = 'essai_ppk_date'
JOUR, SEMAINE, GPS0, INTERCALAIRES = 86400, 604800, 315964800, 18
FAKETIME = '/usr/lib/x86_64-linux-gnu/faketime/libfaketimeMT.so.1'
LAT, LON, H = 45.0005, 3.0, 302.0
EPHEMERIDES = {1019, 1020, 1042, 1044, 1045, 1046}
verifier, attendre = ppk.verifier, ppk.attendre


def adresse(n=iter(range(10 ** 6))):
    """Une adresse par requête : le quota par minute n'est pas le sujet."""
    k = next(n)
    return f'198.18.{k // 250}.{k % 250 + 1}'


def fini(h, q, rv, job, delai=240):
    """État du travail une fois fini, lu par l'API (l'attente se fait en base : pas de quota)."""
    if not attendre(lambda: q(f"SELECT finished_at IS NOT NULL FROM ppk_jobs WHERE id = '{job}'") == 't', delai):
        return {'state': 'sans fin'}
    return requete(h.port, 'GET', f'/api/v1/rover/ppk/{job}', jeton=rv, ip=adresse())[1] or {'state': 'illisible'}


def jour(t):
    return time.strftime('%Y-%m-%d', time.gmtime(t))


def sans_ephemerides(b, garder=lambda charge: False):
    """Le même journal, éphémérides retirées, sauf celles que `garder` retient."""
    out, i = bytearray(), 0
    while i + 6 <= len(b):
        n = ((b[i + 1] & 3) << 8 | b[i + 2]) + 6
        assert b[i] == 0xD3, 'journal simulé mal tramé'
        if (b[i + 3] << 4 | b[i + 4] >> 4) not in EPHEMERIDES or garder(b[i + 3:i + n - 3]):
            out += b[i:i + n]
        i += n
    return bytes(out)


class Ciel:
    """Archive de la base et journal de rover simulés autour de t, dans la semaine de t et ses voisines."""

    def __init__(self, gnss, racine, now):
        self.gnss, self.racine, self.now = str(gnss), racine, now
        self.archive = racine / 'hub' / 'archive'

    def _lancer(self, *a):
        subprocess.run([self.gnss, *map(str, a)], check=True, timeout=600, env={'ASAN_OPTIONS': 'detect_leaks=1'})

    def journal(self, mp, t, lat=LAT):
        """Une base par cas : ses archives ne portent que ces semaines-là."""
        ref = (t // JOUR - 1) * JOUR
        for k in range(-2, 3):
            t2 = t + k * SEMAINE
            if self.now - 25 * JOUR < t2 < self.now - 600:
                # Le ciel avance de 4 min par jour : 28 min par semaine.
                tmp = self.racine / f'tmp-{mp}-{k}'
                self._lancer('archive', tmp, mp, t2 - 60, 180, 1, 7, 1, 45.0, 3.0, 300.0, 0,
                             ref + k * SEMAINE - k * 1680)
                for f in (tmp / mp).glob('*/*.rtcm3'):
                    d = self.archive / mp / f.parent.name / f.name
                    d.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(f, d)
                shutil.rmtree(tmp)
        f = self.racine / f'{mp}.rtcm3'
        self._lancer('rover', f, t, 60, 1, 7, 9, lat, LON, H, 0, 0, ref)
        return f.read_bytes()


def deposer(port, jeton, mp, corps, near=None, cle=None):
    """(statut, réponse) d'un dépôt."""
    q = f'mountpoint={mp}&q=0' + (f'&near={near}' if near is not None else '')
    tete = (f'POST /api/v1/rover/ppk?{q} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
            f'X-Forwarded-For: {adresse()}\r\nAuthorization: Bearer {jeton}\r\nIdempotency-Key: {cle or uuid.uuid4()}\r\n'
            f'Content-Type: application/octet-stream\r\nContent-Length: {len(corps)}\r\n\r\n').encode()
    recu = b''
    with socket.create_connection(('127.0.0.1', port), timeout=60) as s:
        try:
            s.sendall(tete + corps)
        except OSError:
            pass  # refus avant la lecture du corps
        try:
            while c := s.recv(65536):
                recu += c
        except OSError:
            pass
    e, _, c = recu.partition(b'\r\n\r\n')
    try:
        return int(e.split()[1]), json.loads(c)
    except (IndexError, ValueError):
        return 0, {}


def lire_csv(port, jeton, job):
    with socket.create_connection(('127.0.0.1', port), timeout=60) as s:
        s.sendall((f'GET /api/v1/rover/ppk/{job}/positions.csv HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
                   f'X-Forwarded-For: {adresse()}\r\nAuthorization: Bearer {jeton}\r\n\r\n').encode())
        r = b''
        while c := s.recv(65536):
            r += c
    return list(csv.DictReader(io.StringIO(r.partition(b'\r\n\r\n')[2].decode())))


def calcul(h, rv, mp, corps, near=None):
    st, js = deposer(h.port, rv, mp, corps, near)
    if st != 202:
        return {'state': f'HTTP {st}', 'error': json.dumps(js, ensure_ascii=False)}, []
    r = fini(h, h.q, rv, js['job_id'])
    return r, lire_csv(h.port, rv, js['job_id']) if r['state'] in ('done', 'partial') else []


def justes(lignes, t, lat=LAT):
    """Positions à la bonne date et au bon endroit : une minute de mesures donne mieux que 2 m, une autre
    semaine des kilomètres, ou rien."""
    if not lignes:
        return False
    for x in lignes:
        dn = (float(x['lat_deg']) - lat) * 111132.0
        de = (float(x['lon_deg']) - LON) * 111320.0 * math.cos(math.radians(lat))
        if not (t - 1 <= float(x['unix_s']) <= t + 61 and math.hypot(dn, de) < 2 and abs(float(x['h_ell_m']) - H) < 3):
            return False
    return True


def reussi(h, rv, mp, corps, t, source, quoi, near=None, lat=LAT):
    r, lignes = calcul(h, rv, mp, corps, near)
    d = (r.get('summary') or {}).get('date') or {}
    verifier(r['state'] == 'done' and justes(lignes, t, lat), f'{quoi} : positions justes',
             f"{r['state']} {r.get('error')} {d} {lignes[:1]}")
    verifier(d.get('source') == source and d.get('start_utc', '')[:10] == jour(t) and ('note' in d) == (source == 'supposée'),
             f'{quoi} : date {jour(t)}, {source}', d)


def refuse(h, rv, mp, corps, attendu, quoi, near=None):
    r, lignes = calcul(h, rv, mp, corps, near)
    verifier(r['state'] == 'failed' and not lignes and all(x in (r['error'] or '') for x in attendu),
             f'{quoi} : refusé, et dit pourquoi', f"{r['state']} {r.get('error')}")


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    now = int(time.time()) + args.decalage
    ciel = Ciel(Path(args.gnss).resolve(), racine, now)
    # Heures fixes, paires et impaires, dont minuit : l'essai ne dépend pas de l'heure où il est joué.
    cas = {f'{k} jours': now // JOUR * JOUR - k * JOUR + h * 3600 for k, h in ((1, 21), (2, 0), (5, 1), (10, 14))}
    # Changement de semaine GPS : minuit UTC moins 18 s, dans la nuit de samedi à dimanche.
    dim = (now - GPS0) // SEMAINE * SEMAINE + GPS0 - INTERCALAIRES
    if dim > now - 7200:
        dim -= SEMAINE
    minuit = now // JOUR * JOUR - 4 * JOUR
    if minuit % SEMAINE == dim // JOUR * JOUR % SEMAINE + JOUR:
        minuit -= JOUR
    cas |= {'autour de minuit': minuit - 30, 'à cheval sur le changement de semaine': dim - 30,
            'juste avant le changement de semaine': dim - SEMAINE - 1800,
            'juste après le changement de semaine': dim - SEMAINE + 1800,
            'à cheval, une semaine plus tôt': dim - SEMAINE - 30}
    with ThreadPoolExecutor(3) as ex:
        lus = ex.map(lambda x: ciel.journal(f'CT{x[0]:02}', x[1]), enumerate(cas.values(), 1))
        journaux = {k: (f'CT{i:02}', t, b) for i, ((k, t), b) in enumerate(zip(cas.items(), lus), 1)}
    env = {'ADMIN_PASSWORD': ppk.ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32', 'HUB_ARCHIVE_DAYS': '30'}
    if args.decalage:
        env |= {'LD_PRELOAD': FAKETIME, 'FAKETIME': f'{args.decalage:+d}s',
                'ASAN_OPTIONS': 'detect_leaks=1:verify_asan_link_order=0'}
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', env)
    try:
        verifier(h.attendre(), 'le hub démarre')
        h.q = q
        for mp, _, _ in journaux.values():
            q(ppk.BASE.replace('CT01', mp).replace('Ct01', mp.title()))
        admin = (login(h.port, 'admin', ppk.ADMIN, '198.51.100.70')[1] or {}).get('token', '')
        engins = iter([ppk.appareil(h, admin, f'engin {i}')[0] for i in range(12)])  # 30 requêtes par minute chacun
        print('== journaux avec éphémérides, sans date donnée')
        for i, (k, (mp, t, b)) in enumerate(journaux.items()):
            rv = next(engins) if i % 5 == 0 else rv
            reussi(h, rv, mp, b, t, 'journal', k)
        print('== journaux sans éphémérides, date donnée')
        for i, (k, (mp, t, b)) in enumerate(journaux.items()):
            rv = next(engins) if i % 5 == 0 else rv
            reussi(h, rv, mp, sans_ephemerides(b), t, 'demande', k, jour(t) if i % 2 else min(t + 40000, now))
        print('== journaux sans éphémérides, sans date')
        rv = next(engins)
        for k, (mp, t, b) in journaux.items():
            if now - t < SEMAINE:
                reussi(h, rv, mp, sans_ephemerides(b), t, 'supposée', k)
        mp, t, b = journaux['10 jours']
        refuse(h, rv, mp, sans_ephemerides(b), ['mesures ne correspondent pas', 'date supposée', jour(t + SEMAINE), 'near='],
               '10 jours, rien ne le date')
        refuse(h, rv, mp, sans_ephemerides(b), ['mesures ne correspondent pas', 'demande', jour(t - SEMAINE)],
               '10 jours sans éphémérides, fausse date donnée', jour(t - SEMAINE))
        print('== désaccords')
        rv = next(engins)
        refuse(h, rv, mp, b, ['near', jour(t), jour(t + SEMAINE)], 'date donnée contraire au journal', jour(t + SEMAINE))
        vieux = t - 3 * SEMAINE
        r, _ = calcul(h, rv, mp, sans_ephemerides(b), jour(vieux))
        verifier(r['state'] == 'failed' and 'aucune donnée archivée' in r['error'] and jour(vieux) in r['error']
                 and 'demande' in r['error'], 'base sans archive à la date donnée : dit, avec la date', r)
        mp2, t2, b2 = journaux['2 jours']
        # Une base peut avoir l'heure d'avant minuit dans un autre dossier : les deux jours sont retirés.
        for x in (t2 - 60, t2 + 120):
            shutil.rmtree(ciel.archive / mp2 / time.strftime('%Y%m%d', time.gmtime(x)), ignore_errors=True)
        refuse(h, rv, mp2, sans_ephemerides(b2), ['aucune donnée archivée', 'date supposée', jour(t2), 'near='],
               'base sans archive, date supposée')
        # Archive rangée à une fausse date.
        mp5, t5, b5 = journaux['5 jours']
        for x in (t5 - 60, t5 + 120):
            de, vers = (ciel.archive / mp5 / time.strftime('%Y%m%d/%H.rtcm3', time.gmtime(y)) for y in (x - SEMAINE, x))
            shutil.copyfile(de, vers)
        refuse(h, rv, mp5, b5, ['mesures ne correspondent pas', 'aucune position', 'journal'], 'mesures de la base d\'une autre semaine')
        print('== contrôle par les mesures')
        loin = ciel.journal('CT20', t, 53.0)
        q(ppk.BASE.replace('CT01', 'CT20').replace('Ct01', 'Ct20'))
        rv = next(engins)
        reussi(h, rv, 'CT20', loin, t, 'journal', 'base à 890 km', lat=53.0)
        reussi(h, rv, 'CT20', sans_ephemerides(loin), t, 'demande', 'base à 890 km, date donnée', jour(t), lat=53.0)
        for f in (ciel.archive / 'CT20').glob('*/*.rtcm3'):
            f.write_bytes(sans_ephemerides(f.read_bytes()))
        refuse(h, rv, 'CT20', sans_ephemerides(loin), ['vérifier la date', 'aucune position', 'demande'],
               'aucune éphéméride nulle part', jour(t))
        # Seules éphémérides GPS gardées : heure de référence (octets 36 et 37, pas de 16 s) le dimanche matin.
        mp6, t6, b6 = journaux['juste avant le changement de semaine']
        gps = sans_ephemerides(b6, lambda c: c[0] << 4 | c[1] >> 4 == 1019 and int.from_bytes(c[36:38], 'big') < 1000)
        reussi(h, rv, mp6, gps, t6, 'journal', 'deux semaines possibles, la première est la bonne')
        for x in (t6 - 60, t6 + 120):
            shutil.rmtree(ciel.archive / mp6 / time.strftime('%Y%m%d', time.gmtime(x)), ignore_errors=True)
        refuse(h, rv, mp6, gps, ['changement de semaine', f'essayé au {jour(t6 + SEMAINE)} et au {jour(t6)}'],
               'deux semaines possibles, aucune ne va')
        print('== paramètre near')
        rv = next(engins)
        for v in ('hier', '', '2026-02-30', '-1', '1e9', jour(now + 3 * JOUR), str(now + 90000)):
            st, js = deposer(h.port, rv, mp, b, v)
            verifier(st == 400 and 'near' in json.dumps(js), f'near={v} : 400', f'{st} {js}')
        cle = str(uuid.uuid4())
        st, a = deposer(h.port, rv, mp, b, jour(t), cle)
        st2, a2 = deposer(h.port, rv, mp, b, jour(t), cle)
        st3, _ = deposer(h.port, rv, mp, b, jour(t - JOUR), cle)
        st4, _ = deposer(h.port, rv, mp, b, None, cle)
        verifier((st, st2, st3, st4) == (202, 202, 422, 422) and a['job_id'] == a2['job_id'],
                 'même clé : même date rejouée, autre date refusée', (st, st2, st3, st4))
        attendre(lambda: not {'running', 'queued'} & ppk.etats(q).keys(), 240)
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt normal du hub', rc)
    socle.sans_rapport_assainisseur(h.chemin_journal.read_text(errors='replace'), 'hub')
    verifier(not socle.ECHECS, 'outils communs sans échec')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--gnss', required=True, help='mh-gnss (archive et journaux simulés)')
    ap.add_argument('--decalage', type=int, default=0, metavar='S',
                    help='horloge du hub et de l\'essai décalée de S secondes (libfaketime), pour le jouer à une autre heure')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-ppk-date-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ppk.ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_ppk_date : {len(ppk.ECHECS)} échec(s)')
    return 1 if ppk.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
