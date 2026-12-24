#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai du contrôle croisé EPN du hub C (src/routes_epn.c, src/tro_epn.c), propre au hub C.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, avec
un FAUX serveur de produits SINEX-TRO sur 127.0.0.1 (aucun accès à l'EPN), écrit des solutions PPP
(base_ppp) comme gnss-ppp, puis vérifie :

  - droits : 401 sans compte, 403 pour un propriétaire de bases, lecture par l'opérateur, 403 en
    écriture et pour le téléchargement ;
  - éteint par défaut : aucun téléchargement (409), aucune requête reçue par le faux serveur ;
  - réglage : modèle d'adresse refusé (accolade inconnue, schéma, identifiants, sans hôte),
    allumage refusé sans adresse, une ligne de moderation_log par changement réel ;
  - station de référence : code refusé s'il n'a pas 4 ou 9 capitales ou chiffres, journalisée ;
  - comparaison : écarts recalculés ici à part (moyenne des ZTD de la base sur ± 30 min, ZHD de
    Saastamoinen, temps GPS ramené à l'UTC, réduction hydrostatique), au dixième de millimètre ;
    produit gzip identique au produit en clair ; aucun seuil ni verdict ; gardée et relue ;
  - produit amont : 404, illisible, « .Z », trop gros, redirection : 502 sans rien garder ;
    station absente : 404 ; requêtes reçues : GET, adresse développée, aucun identifiant ;
  - pendant un téléchargement qui dure : un second contrôle de la même base est refusé (409, un seul
    téléchargement) ; station changée ou contrôle éteint : résultat ni gardé ni rendu (409) ;
  - éteint de nouveau : comparaisons effacées.

  tools/base_jetable.sh python3 -I tools/essai_meteo_epn.py [--c build/mh-backoffice-san]
"""
import argparse
import gzip
import http.server
import json
import math
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import threading
import time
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




# --- faux serveur de produits (127.0.0.1 seulement) ----------------------------------------------
class Produits:
    def __init__(self):
        self.fichiers = {}
        self.requetes = []
        self.porte = None  # threading.Event : la réponse attend qu'elle s'ouvre

    def demarrer(self):
        prod = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                prod.requetes.append((self.command, self.path, dict(self.headers)))
                if prod.porte:
                    prod.porte.wait(20)
                rep = prod.fichiers.get(self.path.split('?')[0])
                if rep is None:
                    self.send_response(404)
                    self.send_header('Content-Length', '3')
                    self.end_headers()
                    self.wfile.write(b'non')
                    return
                statut, corps, tetes = rep
                self.send_response(statut)
                for k, v in tetes.items():
                    self.send_header(k, v)
                self.send_header('Content-Length', str(len(corps)))
                self.end_headers()
                try:
                    self.wfile.write(corps)
                except (BrokenPipeError, ConnectionResetError):
                    pass

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


def produit_sinex(jour, sites):
    """Produit SINEX-TRO 2.00 à la manière du produit combiné : TROTOT et STDDEV en mm, temps GPS."""
    doy = jour.timetuple().tm_yday
    a = jour.year
    l = [f'%=TRO 2.00 EUR {a:04d}:{doy:03d}:00000 EUR {a:04d}:{doy:03d}:00000 {a:04d}:{doy + 1:03d}:00000 P MIX',
         '+TROP/DESCRIPTION', ' TROPO SAMPLING INTERVAL          3600', ' TIME SYSTEM                      G',
         ' TROPO PARAMETER NAMES            TROTOT STDDEV', ' TROPO PARAMETER UNITS            1e+03  1e+03',
         ' TROPO PARAMETER WIDTH            6      6', '-TROP/DESCRIPTION', '+SITE/COORDINATES',
         '*STATION__ PT SOLN T __DATA_START__ __DATA_END____ __STA_X_____ __STA_Y_____ __STA_Z_____ SYSTEM REMRK']
    for code, (x, y, z), _ in sites:
        l.append(f' {code}  A    1 P {a:04d}:{doy:03d}:00000 {a:04d}:{doy + 1:03d}:00000 {x:12.3f} {y:12.3f}'
                 f' {z:12.3f} ITRF20 EUR')
    l += ['-SITE/COORDINATES', '+TROP/SOLUTION', '*STATION__ ____EPOCH_____ TROTOT STDDEV']
    for code, _, valeurs in sites:
        for sec, ztd_mm, sig in valeurs:
            j, s = doy + sec // 86400, sec % 86400 + 18  # temps GPS = UTC + 18 s
            l.append(f' {code} {a:04d}:{j:03d}:{s:05d} {ztd_mm:6.1f} {sig:6.1f}')
    l += ['-TROP/SOLUTION', '%=ENDTRO', '']
    return '\n'.join(l).encode('ascii')


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    hub = banc.Hub('c-meteo-epn', Path(args.c).resolve(), env, port, racine)
    prod = Produits()
    prod.demarrer()
    secrets_vus = [st['admin_password']]
    R = '/api/v1/meteo/epn/settings'
    B = '/api/v1/bases/CT01/tropo/epn'
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            jetons[role] = connexion(port, nom, mdp)

        # Base à 600 m près de la station de référence (956 m) ; une solution par minute toute la journée.
        lat, lon, h = 46.9, 7.5, 600.0
        bx, by, bz = vers_ecef(lat, lon, h)
        rx, ry, rz = vers_ecef(46.877, 7.465, 956.0)
        psql(st['pg_port'], "INSERT INTO bases (mountpoint, origin, country, ref_x, ref_y, ref_z) VALUES"
             f" ('CT01', 'local', 'CHE', {bx!r}, {by!r}, {bz!r}), ('VIDE', 'local', '', NULL, NULL, NULL)")
        jour = (datetime.now(timezone.utc) - timedelta(days=3)).replace(hour=0, minute=0, second=0, microsecond=0)
        t0 = int(jour.timestamp())
        base = []
        zb = zhd(bx, by, bz)
        for i in range(1440):
            base.append((t0 + 60 * i + 5, zb + 0.12 + 0.03 * math.sin(i / 90)))
        psql(st['pg_port'], 'INSERT INTO base_ppp (mountpoint, at, ztd_wet, x, y, z, n_sat, fixed)'
             f" SELECT 'CT01', to_timestamp({t0} + 60 * i + 5), 0.12 + 0.03 * sin(i / 90.0), {bx!r}, {by!r}, {bz!r},"
             ' 12, false FROM generate_series(0, 1439) AS i')
        date = jour.strftime('%Y-%m-%d')
        doy = jour.timetuple().tm_yday
        # Référence : une époque par heure de 00:00 à 24:00 (la dernière est le lendemain : écartée).
        ref = [(3600 * k, round(2400.0 + 10 * math.cos(k / 4), 1), 1.2) for k in range(25)]
        sites = [('ZIMM00CHE', (rx, ry, rz), ref), ('WTZR00DEU', vers_ecef(49.14, 12.88, 666.0), [(3600, 2300.0, 1.0)])]
        texte = produit_sinex(jour, sites)
        semaine = (t0 - 315964800) // 86400
        chemin = f'/prod/{jour.year}/{doy:03d}/ZIMM00CHE_{semaine // 7:04d}{semaine % 7}_zimm.TRO'
        prod.fichiers[chemin] = (200, texte, {})
        prod.fichiers[chemin + '.gz'] = (200, gzip.compress(texte), {'Content-Type': 'application/gzip'})
        modele = f'http://127.0.0.1:{prod.port}/prod/{{YYYY}}/{{DOY}}/{{SITE}}_{{WWWW}}{{D}}_{{site4}}.TRO'
        C = f'{B}/check?date={date}'

        print('Droits')
        for methode, chemin_, corps in (('GET', R, None), ('PUT', R, {'enabled': False}), ('GET', B, None),
                                        ('PUT', B, {'station': 'ZIMM00CHE'}), ('POST', C, None)):
            s, _ = appel(port, methode, chemin_, None, corps)
            verifier(f'{methode} {chemin_} sans compte : 401', s == 401, str(s))
            s, _ = appel(port, methode, chemin_, jetons['owner'], corps)
            verifier(f'{methode} {chemin_} propriétaire de bases : 403', s == 403, str(s))
        for methode, chemin_, corps in (('PUT', R, {'enabled': False}), ('PUT', B, {'station': 'ZIMM00CHE'}),
                                        ('POST', C, None)):
            s, _ = appel(port, methode, chemin_, jetons['operator'], corps)
            verifier(f'{methode} {chemin_} opérateur : 403', s == 403, str(s))

        print('Éteint par défaut')
        s, v = appel(port, 'GET', R, jetons['operator'])
        verifier('réglage par défaut : éteint, sans adresse', s == 200 and v['enabled'] is False and v['url'] == ''
                 and v['setting_unreadable'] is False and '{SITE}' in v['placeholders'], f'{s} {message(v)}')
        s, v = appel(port, 'GET', B, jetons['operator'])
        verifier('base : ni station ni comparaison', s == 200 and v == {
            'enabled': False, 'url_set': False, 'mountpoint': 'CT01', 'station': None, 'last': None}, f'{s} {message(v)}')
        s, v = appel(port, 'POST', C, admin)
        verifier('contrôle refusé (409)', s == 409, f'{s} {message(v)}')

        print('Réglage')
        for corps, motif in (({'enabled': True}, 'allumé sans adresse'),
                             ({'enabled': True, 'url': modele.replace('{DOY}', '{JOUR}')}, 'accolade inconnue'),
                             ({'enabled': True, 'url': 'ftp://127.0.0.1/{SITE}'}, 'schéma ftp'),
                             ({'enabled': True, 'url': f'http://u:p@127.0.0.1:{prod.port}/{{SITE}}'}, 'identifiants'),
                             ({'enabled': True, 'url': 'http:///{SITE}'}, 'sans hôte'),
                             ({'enabled': True, 'url': 'a' * 600}, 'trop long'),
                             ({'enabled': True, 'url': modele, 'cle': 'x'}, 'champ inconnu'),
                             ({'url': modele}, 'enabled absent')):
            s, v = appel(port, 'PUT', R, admin, corps)
            verifier(f'refusé : {motif}', s in (400, 422), f'{s} {message(v)}')
        verifier('rien d\'écrit après les refus',
                 psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'meteo:epn'") == '0')
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'url': modele})
        verifier('allumé avec l\'adresse', s == 200 and v['enabled'] is True and v['url'] == modele, f'{s} {message(v)}')
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'url': modele})
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_epn'")
        verifier('une ligne de journal par changement réel', n == '1', n)
        s, v = appel(port, 'POST', C, admin)
        verifier('sans station : 409', s == 409 and 'station' in (v or {}).get('error', ''), f'{s} {message(v)}')

        print('Station de référence')
        for corps in ({'station': 'zimm'}, {'station': 'ZIM'}, {'station': 'ZIMM00CH!'}, {'station': 'ZIMM0'},
                      {'station': 'ZIMM00CHE', 'x': 1}):
            s, v = appel(port, 'PUT', B, admin, corps)
            verifier(f'station refusée : {message(corps)}', s in (400, 422), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', '/api/v1/bases/INCONNUE/tropo/epn', admin, {'station': 'ZIMM00CHE'})
        verifier('base inconnue : 404', s == 404, str(s))
        s, v = appel(port, 'PUT', B, admin, {'station': 'ZIMM00CHE'})
        verifier('station choisie', s == 200 and v['station'] == 'ZIMM00CHE' and v['last'] is None, f'{s} {message(v)}')
        s, v = appel(port, 'PUT', B, admin, {'station': 'ZIMM00CHE'})
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_epn_station'")
        verifier('station journalisée une fois', n == '1', n)

        print('Refus avant téléchargement')
        avant = len(prod.requetes)
        for q, attendu in (('date=2026-02-30', 400), ('', 400),
                           (f'date={(datetime.now(timezone.utc) + timedelta(days=2)):%Y-%m-%d}', 400),
                           (f'date={(jour - timedelta(days=5)):%Y-%m-%d}', 404)):
            s, v = appel(port, 'POST', f'{B}/check?{q}', admin)
            verifier(f'contrôle {q or "sans date"} : {attendu}', s == attendu, f'{s} {message(v)}')
        s, v = appel(port, 'POST', f'/api/v1/bases/VIDE/tropo/epn/check?date={date}', admin)
        verifier('base sans station : 409', s == 409, f'{s} {message(v)}')
        verifier('aucune requête au faux serveur', len(prod.requetes) == avant, str(prod.requetes[avant:]))

        print('Comparaison')
        s, v = appel(port, 'POST', C, admin)
        verifier('contrôle fait', s == 200 and v is not None, f'{s} {message(v)}')
        v = v or {}
        req = prod.requetes[-1] if prod.requetes else ('', '', {})
        verifier('requête GET sur l\'adresse développée', req[0] == 'GET' and req[1] == chemin, str(req[:2]))
        tetes = {k.lower(): x for k, x in req[2].items()}
        verifier('aucun identifiant envoyé', 'authorization' not in tetes and 'cookie' not in tetes
                 and tetes.get('user-agent') == 'RTK Community-hub', message(tetes))
        reduction = zb - zhd(rx, ry, rz)
        attendus = []
        for sec, ztd_mm, _ in ref:
            t = t0 + sec
            if t >= t0 + 86400:
                continue
            pts = [z for (tb, z) in base if t - 1800 <= tb < t + 1800]
            moy = sum(pts) / len(pts)
            attendus.append((t, len(pts), (moy - ztd_mm / 1000) * 1000, (moy - ztd_mm / 1000 - reduction) * 1000))
        ep = v.get('epochs', [])
        verifier('24 époques (lendemain écarté)', len(ep) == 24 == len(attendus), str(len(ep)))
        mauvais = 0
        for e, (t, n, g, gr) in zip(ep, attendus):
            ok = (e['t'] == datetime.fromtimestamp(t, timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
                  and e['n_base'] == n and abs(e['gap_mm'] - g) <= 0.051 and abs(e['gap_reduced_mm'] - gr) <= 0.051
                  and e['sigma_mm'] == 1.2)
            mauvais += not ok
            if not ok:
                print('    ', e, (t, n, g, gr))
        verifier('écarts recalculés à part (0,1 mm)', mauvais == 0, f'{mauvais} mauvais')
        verifier('première époque : demi-fenêtre (30 solutions)', ep and ep[0]['n_base'] == 30, message(ep[:1]))
        gaps = [a[2] for a in attendus]
        moy = sum(gaps) / len(gaps)
        verifier('statistiques brutes', v.get('raw', {}).get('n') == 24 and abs(v['raw']['mean_mm'] - moy) <= 0.051
                 and abs(v['raw']['max_mm'] - max(gaps)) <= 0.051, message(v.get('raw')))
        verifier('réduction hydrostatique', v.get('height_reduction') is True
                 and abs(v['hydrostatic_reduction_mm'] - reduction * 1000) <= 0.051
                 and abs(v['height_diff_m'] + 356.0) < 0.02, message({k: v.get(k) for k in (
                     'hydrostatic_reduction_mm', 'height_diff_m', 'distance_km')}))
        d = math.dist((bx, by, bz), (rx, ry, rz)) / 1000
        verifier('distance', abs(v.get('distance_km', 0) - d) < 0.006, f"{v.get('distance_km')} {d}")
        verifier('aucun seuil ni verdict', v.get('threshold', 0) is None and v.get('verdict', 0) is None
                 and '§ 4 ter' in v.get('note', ''), message({k: v.get(k) for k in ('threshold', 'verdict', 'note')}))
        verifier('produit décrit', v.get('file') == {'agency': 'EUR', 'sampling_s': 3600, 'time_system': 'GPS',
                                                      'rejected_rows': 0} and v.get('station') == 'ZIMM00CHE'
                 and v.get('window_half_s') == 1800 and v.get('base_epochs') == 1440, message(v.get('file')))
        s, w = appel(port, 'GET', B, jetons['operator'])
        verifier('comparaison gardée et relue', s == 200 and w['last'] == v, f'{s}')

        print('Produit gzip')
        s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'url': modele + '.gz'})
        s, g = appel(port, 'POST', C, admin)
        verifier('mêmes écarts depuis le .gz', s == 200 and g['epochs'] == v['epochs'] and g['raw'] == v['raw'],
                 f'{s} {message(g)[:200]}')

        print('Produit amont en défaut')
        cas = [('404', 404, None), ('illisible', 200, b'pas du SINEX\n'), ('Z', 200, b'\x1f\x9d\x90abc'),
               ('gros', 200, b'%' * (33 * 1024 * 1024)), ('redirige', 302, b''),
               ('tronque', 200, texte[:len(texte) // 2]), ('gzabime', 200, gzip.compress(texte)[:200])]
        for nom, statut, corps in cas:
            p = f'/defaut/{nom}/{{SITE}}'
            if corps is not None:
                tetes_ = {'Location': f'http://127.0.0.1:{prod.port}{chemin}'} if statut == 302 else {}
                prod.fichiers[p.replace('{SITE}', 'ZIMM00CHE')] = (statut, corps, tetes_)
            s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'url': f'http://127.0.0.1:{prod.port}{p}'})
            s, e = appel(port, 'POST', C, admin)
            verifier(f'amont {nom} : 502', s == 502 and (e or {}).get('code') == 'upstream_unavailable', f'{s} {message(e)}')
        s, w = appel(port, 'GET', B, admin)
        verifier('dernière bonne comparaison gardée', s == 200 and w['last'] == g, f'{s}')
        prod.fichiers['/autre/ZIMM00CHE'] = (200, produit_sinex(jour, sites[1:]), {})
        s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'url': f'http://127.0.0.1:{prod.port}/autre/{{SITE}}'})
        s, e = appel(port, 'POST', C, admin)
        verifier('station absente du produit : 404', s == 404, f'{s} {message(e)}')
        verifier('toutes les requêtes en GET sans identifiant', all(
            r[0] == 'GET' and not any(k.lower() in ('authorization', 'cookie') for k in r[2]) for r in prod.requetes))

        print('Changement de station, puis éteint')
        s, w = appel(port, 'PUT', B, admin, {'station': 'WTZR00DEU'})
        verifier('autre station : ancienne comparaison effacée', s == 200 and w['last'] is None, f'{s} {message(w)}')
        s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'url': modele})
        s, _ = appel(port, 'PUT', B, admin, {'station': 'ZIMM00CHE'})
        s, _ = appel(port, 'POST', C, admin)
        verifier('nouvelle comparaison', s == 200, str(s))
        s, e = appel(port, 'POST', C, admin)
        verifier('contrôle suivant accepté (verrou rendu)', s == 200, f'{s} {message(e)}')

        print('Pendant un téléchargement qui dure')
        psql(st['pg_port'], "DELETE FROM settings WHERE key = 'meteo:epn:dernier:CT01'")

        def pendant(action):
            """Lance un contrôle, attend que le faux serveur l'ait reçu, fait « action », puis laisse répondre."""
            avant, prod.porte, rendu = len(prod.requetes), threading.Event(), []
            fil = threading.Thread(target=lambda: rendu.append(appel(port, 'POST', C, admin)))
            fil.start()
            try:
                fin = time.monotonic() + 15
                while len(prod.requetes) == avant and time.monotonic() < fin:
                    time.sleep(0.02)
                fait = action()
            finally:
                prod.porte.set()
                fil.join(30)
                prod.porte = None
            return fait, rendu[0] if rendu else (0, None), len(prod.requetes) - avant

        def second():
            # Sans le refus, ce second contrôle partirait et attendrait la porte : elle s'ouvre après 3 s.
            threading.Timer(3, prod.porte.set).start()
            return appel(port, 'POST', C, admin)
        (s2, e2), (s, e), recues = pendant(second)
        verifier('second contrôle de la même base : 409', s2 == 409 and 'déjà en cours' in (e2 or {}).get('error', ''),
                 f'{s2} {message(e2)[:200]}')
        verifier('un seul téléchargement, premier contrôle rendu', recues == 1 and s == 200, f'{recues} {s}')
        _, (s, e), _ = pendant(lambda: appel(port, 'PUT', B, admin, {'station': 'WTZR00DEU'}))
        verifier('station changée pendant le contrôle : 409', s == 409, f'{s} {message(e)[:200]}')
        s, w = appel(port, 'GET', B, admin)
        verifier('station changée : aucun résultat de l\'ancienne station', s == 200 and w['station'] == 'WTZR00DEU'
                 and w['last'] is None, f'{s} {message(w)[:200]}')
        s, _ = appel(port, 'PUT', B, admin, {'station': 'ZIMM00CHE'})
        _, (s, e), _ = pendant(lambda: appel(port, 'PUT', R, admin, {'enabled': False}))
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key LIKE 'meteo:epn:dernier:%'")
        verifier('éteint pendant le contrôle : 409, rien de gardé', s == 409 and n == '0', f'{s} {n} {message(e)[:200]}')
        s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'url': modele})
        s, _ = appel(port, 'POST', C, admin)
        verifier('rallumé : comparaison faite', s == 200, str(s))
        s, _ = appel(port, 'PUT', R, admin, {'enabled': False})
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key LIKE 'meteo:epn:dernier:%'")
        verifier('éteint : comparaisons effacées', s == 200 and n == '0', f'{s} {n}')
        s, w = appel(port, 'GET', B, admin)
        verifier('éteint : station gardée, rien d\'autre', s == 200 and w['enabled'] is False
                 and w['station'] == 'ZIMM00CHE' and w['last'] is None, f'{s} {message(w)}')
        s, e = appel(port, 'POST', C, admin)
        verifier('éteint : contrôle refusé', s == 409, str(s))
        verifier('éteint : le refus mène à la page qui l\'allume',
                 'Réseau › Météo et ionosphère' in (e or {}).get('error', ''), message(e))
        psql(st['pg_port'], "UPDATE settings SET value = '{\"enabled\": true, \"url\": \"{X}\"}' WHERE key = 'meteo:epn'")
        s, v = appel(port, 'GET', R, admin)
        verifier('réglage illisible : éteint et signalé', s == 200 and v['enabled'] is False
                 and v['setting_unreadable'] is True, f'{s} {message(v)}')
    finally:
        rc = hub.arreter()
        prod.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-meteo-epn.log').read_text(errors='replace')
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
        sys.exit('essai_meteo_epn : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-meteo-epn.'))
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
    print(f'essai_meteo_epn : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
