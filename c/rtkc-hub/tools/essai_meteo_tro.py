#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de l'export SINEX-TRO du hub C (src/routes_tro.c, src/tro.c), propre au hub C.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1,
écrit lui-même des solutions PPP (base_ppp) comme gnss-ppp, puis vérifie :

  - droits : 401 sans compte, 403 pour un propriétaire de bases, lecture par l'opérateur, 403 en
    écriture pour l'opérateur ;
  - éteint par défaut : réglage « enabled: false », fichier refusé (409), jours non listés ;
  - réglage : code d'agence refusé s'il n'a pas 3 capitales ou chiffres, champ inconnu refusé,
    une ligne de moderation_log par changement réel, journal du hub sans compte ;
  - fichier : date illisible ou à venir (400), base inconnue (404), jour sans donnée (404) ;
    fichier du jour relu par un lecteur Python écrit à part : ZTD = ZHD de Saastamoinen
    (recalculé ici depuis la position) + ztd_wet, au dixième de millimètre près ; solutions d'un
    autre jour, d'une autre base, sans ztd_wet ou sans position écartées ; même seconde : la
    dernière solution l'emporte ; journée incomplète annoncée ; nom de fichier de la notice ;
  - éteint de nouveau : 409.

  tools/base_jetable.sh python3 -I tools/essai_meteo_tro.py [--c build/mh-backoffice-san]
"""
import argparse
import json
import math
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from datetime import datetime, timedelta, timezone
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None, brut=False):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            donnees, statut, entetes = r.read(), r.status, dict(r.headers)
    except urllib.error.HTTPError as e:
        donnees, statut, entetes = e.read(), e.code, dict(e.headers)
    if brut:
        return statut, donnees, {k.lower(): v for k, v in entetes.items()}
    try:
        return statut, json.loads(donnees)
    except ValueError:
        return statut, None


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token']


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''


# --- calcul indépendant (WGS84, Saastamoinen en atmosphère standard, IERS 2010 ch. 9) ---------
A_WGS, F_WGS = 6378137.0, 1 / 298.257223563


def vers_ecef(lat, lon, h):
    e2 = F_WGS * (2 - F_WGS)
    la, lo = math.radians(lat), math.radians(lon)
    n = A_WGS / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo),
            (n * (1 - e2) + h) * math.sin(la))


def depuis_ecef(x, y, z):
    e2 = F_WGS * (2 - F_WGS)
    lon = math.atan2(y, x)
    p = math.hypot(x, y)
    lat = math.atan2(z, p * (1 - e2))
    for _ in range(20):
        n = A_WGS / math.sqrt(1 - e2 * math.sin(lat) ** 2)
        h = p / math.cos(lat) - n
        lat = math.atan2(z, p * (1 - e2 * n / (n + h)))
    n = A_WGS / math.sqrt(1 - e2 * math.sin(lat) ** 2)
    return lat, lon, p / math.cos(lat) - n


def zhd(x, y, z):
    lat, _, h = depuis_ecef(x, y, z)
    h = min(max(h, -500.0), 10000.0)
    pres = 1013.25 * (1 - 2.2557e-5 * h) ** 5.2568
    return 0.0022768 * pres / (1 - 0.00266 * math.cos(2 * lat) - 0.00028 * h / 1e3)


def lire_sinex(texte):
    """Lecteur SINEX-TRO 2.00 minimal, écrit à part du C : blocs, noms, unités, solutions."""
    lignes = texte.split('\n')
    assert lignes[0].startswith('%=TRO 2.00 '), 'en-tête'
    assert lignes[-2] == '%=ENDTRO' and lignes[-1] == '', 'pied'
    blocs, bloc, noms, unites, sol = [], None, None, None, []
    for ln in lignes[1:-2]:
        assert ln[:1] in ('*', '+', '-', ' '), f'premier caractère : {ln!r}'
        if ln.startswith('+'):
            assert bloc is None
            bloc = ln[1:].strip()
            blocs.append(bloc)
        elif ln.startswith('-'):
            assert bloc == ln[1:].strip()
            bloc = None
        elif ln.startswith(' ') and bloc == 'TROP/DESCRIPTION':
            if ln.startswith(' TROPO PARAMETER NAMES'):
                noms = ln.split()[3:]
            elif ln.startswith(' TROPO PARAMETER UNITS'):
                unites = [float(u) for u in ln.split()[3:]]
        elif ln.startswith(' ') and bloc == 'TROP/SOLUTION':
            t = ln.split()
            a, j, s = (int(v) for v in t[1].split(':'))
            inst = datetime(a, 1, 1, tzinfo=timezone.utc) + timedelta(days=j - 1, seconds=s)
            vals = {n: float(v) / u for n, v, u in zip(noms, t[2:], unites)}
            sol.append((t[0], int(inst.timestamp()), vals))
    return blocs, noms, sol


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-meteo-tro', Path(args.c).resolve(), env, port, racine)
    secrets_vus = [st['admin_password']]
    R = '/api/v1/meteo/sinex-tro/settings'
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            verifier(f'compte {nom} créé', s in (200, 201), f'{s} {message(v)}')
            jetons[role] = connexion(port, nom, mdp)

        # Bases et solutions PPP (comme gnss-ppp : une ligne par solution, at = now() à l'écriture).
        lat, lon, h = 45.75, 4.85, 220.0
        x0, y0, z0 = vers_ecef(lat, lon, h)
        psql(st['pg_port'], "INSERT INTO bases (mountpoint, origin, country) VALUES ('CT01', 'local', 'FRA'),"
             " ('AUTRE', 'local', '')")
        jour = (datetime.now(timezone.utc) - timedelta(days=2)).replace(hour=0, minute=0, second=0, microsecond=0)
        veille = jour - timedelta(days=1)
        lignes, attendus = [], {}
        for i in range(0, 600):
            t = jour + timedelta(seconds=60 * i + 7)
            zwd = 0.10 + 0.05 * math.sin(i / 50)
            dx = 0.002 * math.sin(i)
            x, y, z = x0 + dx, y0 - dx, z0 + 0.5 * dx
            lignes.append(f"('CT01', '{t.isoformat()}', {zwd!r}, {x!r}, {y!r}, {z!r}, {10 + i % 7}, false)")
            attendus[int(t.timestamp())] = (zhd(x, y, z) + zwd, 10 + i % 7)
        # même seconde que la dernière : la dernière écrite l'emporte (microsecondes plus loin)
        t = jour + timedelta(seconds=60 * 599 + 7, microseconds=500000)
        lignes.append(f"('CT01', '{t.isoformat()}', 0.2, {x0!r}, {y0!r}, {z0!r}, 21, true)")
        attendus[int(t.timestamp())] = (zhd(x0, y0, z0) + 0.2, 21)
        # écartées : sans ztd_wet, sans position, la veille, une autre base
        lignes.append(f"('CT01', '{(jour + timedelta(hours=11)).isoformat()}', NULL, {x0!r}, {y0!r}, {z0!r}, 9, false)")
        lignes.append(f"('CT01', '{(jour + timedelta(hours=12)).isoformat()}', 0.1, NULL, {y0!r}, {z0!r}, 9, false)")
        lignes.append(f"('CT01', '{(veille + timedelta(hours=23, minutes=59, seconds=59)).isoformat()}', 0.1,"
                      f" {x0!r}, {y0!r}, {z0!r}, 9, false)")
        lignes.append(f"('AUTRE', '{(jour + timedelta(hours=1)).isoformat()}', 0.1, {x0!r}, {y0!r}, {z0!r}, 9, false)")
        psql(st['pg_port'], 'INSERT INTO base_ppp (mountpoint, at, ztd_wet, x, y, z, n_sat, fixed) VALUES '
             + ', '.join(lignes))
        date = jour.strftime('%Y-%m-%d')
        F = f'/api/v1/bases/CT01/tropo/sinex-tro?date={date}'

        print('Droits')
        for methode, chemin, corps in (('GET', R, None), ('PUT', R, {'enabled': True}),
                                       ('GET', '/api/v1/bases/CT01/tropo', None), ('GET', F, None)):
            s, _ = appel(port, methode, chemin, None, corps)
            verifier(f'{methode} {chemin} sans compte : 401', s == 401, f'{s}')
            s, _ = appel(port, methode, chemin, jetons['owner'], corps)
            verifier(f'{methode} {chemin} propriétaire : 403', s == 403, f'{s}')
        s, _ = appel(port, 'PUT', R, jetons['operator'], {'enabled': True})
        verifier('PUT opérateur : 403', s == 403, f'{s}')

        print('Éteint par défaut')
        s, v = appel(port, 'GET', R, jetons['operator'])
        verifier('réglage par défaut : éteint, agence MLP', s == 200 and v == {
            'enabled': False, 'agency': 'MLP', 'default_agency': 'MLP', 'setting_unreadable': False}, f'{s} {message(v)}')
        s, v = appel(port, 'GET', F, admin)
        verifier('fichier refusé tant que c\'est éteint (409)', s == 409, f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/bases/CT01/tropo', admin)
        verifier('jours non listés', s == 200 and v == {'enabled': False, 'mountpoint': 'CT01', 'days': []},
                 f'{s} {message(v)}')

        print('Réglage')
        for corps, motif in (({'enabled': True, 'agency': 'ml'}, 'agence courte'),
                             ({'enabled': True, 'agency': 'mlp'}, 'agence en minuscules'),
                             ({'enabled': True, 'agency': 'ML_'}, 'agence avec _'),
                             ({'enabled': 'oui'}, 'enabled non booléen'),
                             ({'enabled': True, 'contact': 'x@y'}, 'champ inconnu'),
                             ({}, 'enabled absent')):
            s, v = appel(port, 'PUT', R, admin, corps)
            verifier(f'refus : {motif} (400 ou 422)', s in (400, 422), f'{s} {message(v)}')
        verifier('rien d\'écrit après un refus',
                 psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'meteo:sinex_tro'") == '0')
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'agency': 'CT2'})
        verifier('allumé, agence CT2', s == 200 and v['enabled'] is True and v['agency'] == 'CT2', f'{s} {message(v)}')
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'agency': 'CT2'})
        s, v = appel(port, 'PUT', R, admin, {'enabled': True})
        verifier('agence gardée si absente', s == 200 and v['agency'] == 'CT2', f'{s} {message(v)}')
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_sinex_tro'")
        verifier('une ligne de moderation_log par changement réel', n == '1', n)

        print('Jours disponibles')
        s, v = appel(port, 'GET', '/api/v1/bases/CT01/tropo?days=7', jetons['operator'])
        jours = {d['date']: d['epochs'] for d in v.get('days', [])} if s == 200 else {}
        verifier('liste des jours', s == 200 and v['site'] == 'CT0100FRA' and jours.get(date) == 601
                 and jours.get(veille.strftime('%Y-%m-%d')) == 1, f'{s} {message(v)}')
        for q in ('days=0', 'days=32', 'days=x'):
            s, v = appel(port, 'GET', f'/api/v1/bases/CT01/tropo?{q}', admin)
            verifier(f'refus {q} (400)', s == 400, f'{s} {message(v)}')
        s, v = appel(port, 'GET', '/api/v1/bases/INCONNUE/tropo', admin)
        verifier('base inconnue : 404', s == 404, f'{s}')

        print('Fichier')
        for q, attendu in (('date=2026-02-30', 400), ('date=26-12-01', 400), ('', 400),
                           ((f'date={(datetime.now(timezone.utc) + timedelta(days=2)):%Y-%m-%d}'), 400),
                           (f'date={(jour - timedelta(days=5)):%Y-%m-%d}', 404)):
            s, v = appel(port, 'GET', f'/api/v1/bases/CT01/tropo/sinex-tro?{q}', admin)
            verifier(f'« {q} » : {attendu}', s == attendu, f'{s} {message(v)}')
        s, v = appel(port, 'GET', f'/api/v1/bases/INCONNUE/tropo/sinex-tro?date={date}', admin)
        verifier('base inconnue : 404', s == 404, f'{s}')
        s, corps, tetes = appel(port, 'GET', F, jetons['operator'], brut=True)
        verifier('fichier du jour : 200', s == 200, f'{s} {corps[:200]!r}')
        doy = jour.timetuple().tm_yday
        nom = f'CT21DEMRTS_{jour.year:04d}{doy:03d}0000_01D_01M_CT0100FRA_TRO.TRO'
        verifier('nom de fichier de la notice', tetes.get('content-disposition') == f'attachment; filename="{nom}"',
                 tetes.get('content-disposition'))
        verifier('texte ASCII', tetes.get('content-type', '').startswith('text/plain') and all(b < 128 for b in corps))
        texte = corps.decode('ascii', errors='replace')
        blocs, noms, sol = lire_sinex(texte)
        verifier('blocs de la notice', blocs == ['FILE/REFERENCE', 'TROP/DESCRIPTION', 'SITE/ID', 'SITE/COORDINATES',
                                                 'SITE/RECEIVER', 'SITE/ANTENNA', 'SITE/ECCENTRICITY',
                                                 'TROP/SOLUTION'], message(blocs))
        verifier('paramètres : TROTOT et NSAT seulement', noms == ['TROTOT', 'NSAT'], message(noms))
        verifier('600 époques (la seconde écrite deux fois gardée une fois)', len(sol) == 600, str(len(sol)))
        ecart_max, mauvais = 0.0, 0
        for site, t, vals in sol:
            if site != 'CT0100FRA' or t not in attendus:
                mauvais += 1
                continue
            ztd, nsat = attendus[t]
            ecart_max = max(ecart_max, abs(vals['TROTOT'] - ztd))
            mauvais += int(vals['NSAT']) != nsat
        verifier('ZTD relus = ZHD + ztd_wet (≤ 0,05 mm)', mauvais == 0 and ecart_max <= 0.00005 + 1e-9,
                 f'{mauvais} mauvais, écart max {ecart_max * 1000:.4f} mm')
        verifier('même seconde : la dernière solution l\'emporte',
                 any(t == max(attendus) and int(v['NSAT']) == 21 for _, t, v in sol))
        verifier('journée incomplète annoncée', '* 600 epoch(s) of 1440 expected at 60 s (incomplete day)' in texte)
        verifier('agence dans l\'en-tête', texte.startswith('%=TRO 2.00 CT2 '))
        verifier('aucun compte dans le fichier', 'essai-' not in texte and 'admin' not in texte)
        m = re.search(r'\n CT0100FRA A    1 P \S+ \S+ +(\S+) +(\S+) +(\S+) ', texte)
        verifier('position : moyenne des solutions (pas de référence)',
                 m is not None and all(abs(float(m.group(k + 1)) - c) < 0.01 for k, c in enumerate((x0, y0, z0))),
                 m.group(0) if m else '')

        print('Éteint de nouveau')
        s, v = appel(port, 'PUT', R, admin, {'enabled': False})
        s, v = appel(port, 'GET', F, admin)
        verifier('fichier refusé de nouveau (409)', s == 409, f'{s}')
        verifier('le refus mène à la page qui l\'allume',
                 'Réseau › Météo et ionosphère' in (v or {}).get('error', ''), message(v))
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_sinex_tro'")
        verifier('deux changements réels notés', n == '2', n)
        psql(st['pg_port'], "UPDATE settings SET value = '[1]' WHERE key = 'meteo:sinex_tro'")
        s, v = appel(port, 'GET', R, admin)
        verifier('réglage illisible : éteint et signalé', s == 200 and v['enabled'] is False
                 and v['setting_unreadable'] is True, f'{s} {message(v)}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-meteo-tro.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans nom de compte', 'essai-operateur' not in journal and 'essai-proprio' not in journal)
    verifier('journal sans mot de passe', not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_meteo_tro : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-meteo-tro.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_meteo_tro : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
