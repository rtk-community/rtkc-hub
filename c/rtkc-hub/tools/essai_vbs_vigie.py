#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Vigie du VBS (src/routes_vbs_vigie.c, src/vbs_vigie.c, propre au hub C), de bout en bout.

Écrit en salle blanche : le faux vbsd ci-dessous imite seulement la sortie de `vbsd --decide`
décrite par la fiche d'interface (forme des lignes, codes de sortie 0 servi, 2 refusé, 1 erreur),
jamais le vrai programme. Le hub C (assainisseurs) démarre sur une base vide jetable, sur
127.0.0.1. On vérifie :

  1. éteint par défaut : réglage éteint, routes de données 403 feature_disabled, vbsd jamais lancé ;
  2. droits : personnel pour lire, administrateur pour régler ; corps refusé, rien d'écrit ;
  3. allumé (journal de modération et journal du hub) ;
  4. décision par cellule : cellules de la couverture et des rovers, fusionnées par nom, rovers
     servis ou repliés comptés par cellule, rover sans position compté à part, aucune position de
     rover dans la réponse, aucun état « en marche » (null et sa raison) ;
  4 bis. distance au centre : par rover (cellule, règle, distance en km à 0,1 km près (RGPD), calculée ici
     indépendamment sur l'ellipsoïde), raison quand elle manque, médiane des rovers servis, réserve
     de 300 m près des frontières, aucune position de rover ;
  4 ter. cause du repli : règle de vbsd (R1 et son motif), pas de position, fenêtre du caster
     (sous vbs_min_km, au-delà de vbs_max_km, lue dans un bloc « vbs: » écrit ici), cellule servable
     mais rover non servi, vbsd injoignable (faux vbsd TCP arrêté, résultat gardé 30 s), comptes par
     cause et par règle ; bloc « vbs: » absent : fenêtre inconnue, dite ;
  5. cache : rien n'est relancé tant que les fichiers de vbsd ne changent pas ; relancé sinon ;
  6. vbsd en échec : rovers « non décidés », erreur citée, aucun chiffre inventé ;
  7. éteindre vide le cache (journalisé avec le nombre effacé), 403 ensuite, vbsd plus lancé ;
     valeur illisible : éteint, signalé ;
  8. journal du hub sans rapport d'assainisseur, sans position de rover ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_vbs_vigie.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import math
import os
import shutil
import socket
import threading
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0005'
ECHECS = []
R = '/api/v1/vbs/vigie/settings'
CELLS = '/api/v1/vbs/vigie/cells'

# Faux vbsd : `vbsd --cache C --coords D --tiles T --decide LAT LON`. Chaque appel est compté
# dans le fichier « appels » du dossier des fichiers de vbsd ; le fichier « panne » le fait
# échouer comme un vbsd sans réponse (rien sur stdout, code 1).
FAUX_VBSD = r'''#!/bin/sh
dir=$(dirname "$2")
echo "$8 $9" >> "$dir/appels"
if [ -e "$dir/panne" ]; then echo "basecache: cannot read file" >&2; exit 1; fi
case "$8" in
  47.*)
    echo "tile H0100C0200 staid 1234 centre 47.10000 -1.50000 h 52.3 m"
    echo "R2 SERVE: homogeneous UM980 at 18.4 km (2 + 1 backup) (nearest base 9.1 km)"
    echo "  QVNT ETRF2000 UM980 master"
    echo "  QVNS ETRF2000 UM980 aux"
    echo "cluster: master QVNT, 3 auxiliaries, longest baseline 40.2 km, inside hull"
    echo "recipe: dispersive on, L2C preferred, GLONASS off"
    echo "geometry: extrapolation 0.0 km, leverage 1.2, master 9.1 km"
    exit 0 ;;
  *)
    echo "tile H0001C0002 staid 77 centre 45.00000 2.00000 h 300.0 m"
    echo "R1 404: nearest base 8.2 km < 13 km: direct RTK wins outright (nearest base 8.2 km)"
    echo "  BASE1 ETRF2000 MOSAIC-X5 usable"
    exit 2 ;;
esac
'''


def dist_km(lat1, lon1, lat2, lon2):
    """Distance horizontale (km) dans le plan local du premier point, ellipsoïde GRS80."""
    a, f = 6378137.0, 1 / 298.257222101
    e2 = f * (2 - f)

    def ecef(la, lo):
        la, lo = math.radians(la), math.radians(lo)
        n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
        return (n * math.cos(la) * math.cos(lo), n * math.cos(la) * math.sin(lo), n * (1 - e2) * math.sin(la))
    p, q = ecef(lat1, lon1), ecef(lat2, lon2)
    d = [q[i] - p[i] for i in range(3)]
    la, lo = math.radians(lat1), math.radians(lon1)
    e = -math.sin(lo) * d[0] + math.cos(lo) * d[1]
    n = -math.sin(la) * math.cos(lo) * d[0] - math.sin(la) * math.sin(lo) * d[1] + math.cos(la) * d[2]
    return math.hypot(e, n) / 1000


class FauxServeurVbsd:
    """Répond à « GET / » une sourcetable d'une ligne, comme la fiche le décrit (§ E)."""

    def __init__(self):
        self.s = socket.socket()
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(8)
        self.port = self.s.getsockname()[1]
        self.vu = 0
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            with c:
                c.settimeout(2)
                try:
                    c.recv(1024)
                    c.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\n'
                              b'STR;LAT/LON/ALT;VBS by position;RTCM 3.3;\r\nENDSOURCETABLE\r\n')
                    self.vu += 1
                except OSError:
                    pass

    def arreter(self):
        try:
            self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.s.close()


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsv')
    q = lambda sql: socle.psql(base_url, 'essai_vbsv', sql)  # noqa: E731
    outils = racine / 'outils'
    outils.mkdir(parents=True)
    faux = outils / 'vbsd'
    faux.write_text(FAUX_VBSD)
    faux.chmod(0o755)
    vbsdir = racine / 'hub' / 'vbs'
    vbsdir.mkdir(parents=True)
    appels = vbsdir / 'appels'

    def nappels():
        return len(appels.read_text().splitlines()) if appels.exists() else 0

    def fichiers():
        for nom in ('base_cache.json', 'coordinates.json'):
            if not (vbsdir / nom).exists():
                (vbsdir / nom).write_text('{}\n')
        # date changée : une nouvelle génération des fichiers de vbsd
        t = time.time() + nappels()
        os.utime(vbsdir / 'base_cache.json', (t, t))

    serveur = FauxServeurVbsd()
    bloc = outils / 'caster-vbs.yaml'
    bloc.write_text('# bloc lu par le caster (essai)\nvbs:\n  - host:            127.0.0.1\n'
                    f'    port:            {serveur.port}\n    vbs_min_km:      13\n    vbs_max_km:      60\n'
                    '    hysteresis_m:    500\n    vbs_mountpoint:  VBS\n')
    h = socle.Hub(binaire, base_url, 'essai_vbsv', racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'VBS_ENABLE': '1', 'VBSD_BIN': str(faux), 'VBS_MOUNTPOINT': 'VBS',
                   'VBS_CASTER_VBS_FILE': str(bloc)})
    try:
        verifier(h.attendre(), 'le hub démarre')
        fichiers()
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        op, lect = jetons['operator'], jetons['viewer']
        # Couverture (déjà calculée par mh-poller) : deux cellules.
        q("INSERT INTO vbs_coverage (tile, clat, clon, h, staid, served, rule, reason, nearest_km) VALUES"
          " ('H0001C0001', 45.1, 2.1, 280, 76, true, 'R2', 'homogeneous MOSAIC at 30.1 km', 20.3),"
          " ('H0001C0002', 45.0, 2.0, 300, 77, false, 'R1', 'nearest base 8.2 km < 13 km: direct RTK wins outright', 8.2)")
        # Rovers : servi (47,…), replié (45,…), sans position ; ignorés : autre point de montage, session close.
        q("INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, lat, lon, vbs_active) VALUES"
          " (9301, 'client', 'VBS', now() - interval '10 minutes', now(), 47.123456, -1.512345, true),"
          " (9302, 'client', 'VBS', now() - interval '9 minutes', now(), 45.012345, 2.012345, false),"
          " (9303, 'client', 'VBS', now() - interval '8 minutes', now(), NULL, NULL, false),"
          " (9304, 'client', 'QVNT', now() - interval '8 minutes', now(), 47.5, -1.2, false)")
        q("INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, ended_at, lat, lon)"
          " VALUES (9305, 'client', 'VBS', now() - interval '2 hours', now(), now(), 46.5, 1.5)")

        print('== 1. éteint par défaut')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False, 'cache_entries': 0, 'cache_max': 256,
                                      'cache_ttl_s': 300}, 'réglage : éteint, valeur par défaut', json.dumps(js))
        st, js = requete(h.port, 'GET', CELLS, jeton=lect)
        verifier(st == 403 and js and js.get('code') == 'feature_disabled', 'cellules : 403 feature_disabled',
                 f'{st} {js}')
        verifier(nappels() == 0, 'éteint : vbsd jamais lancé', str(nappels()))

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'GET', CELLS)
        verifier(st == 401, 'cellules sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'autre': 1}, jeton=admin)
        verifier(st == 400, 'champ inconnu refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': 'oui'}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'vbs:vigie'") == '0', 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_vigie_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_vigie_on'") == '1',
                 'rallumer un réglage allumé : pas de seconde ligne')

        print('== 4. décision par cellule')
        st, js = requete(h.port, 'GET', CELLS, jeton=lect)
        verifier(st == 200 and js and js.get('enabled') is True, 'cellules : 200', f'{st} {js}')
        js = js or {}
        cells = {c['tile']: c for c in js.get('cells', [])}
        verifier(set(cells) == {'H0001C0001', 'H0001C0002', 'H0100C0200'}, 'trois cellules', json.dumps(sorted(cells)))
        c1, c2, c3 = cells.get('H0001C0001', {}), cells.get('H0001C0002', {}), cells.get('H0100C0200', {})
        verifier(c1.get('sources') == ['coverage'] and c1.get('occupied') is False and c1.get('rovers_served') == 0
                 and c1.get('served') is True and c1.get('rule') == 'R2' and c1.get('nearest_km') == 20.3
                 and c1.get('staid') == 76, 'cellule de la couverture seule', json.dumps(c1))
        verifier(c2.get('sources') == ['coverage', 'rovers'] and c2.get('occupied') is True
                 and c2.get('rovers_fallback') == 1 and c2.get('rovers_served') == 0 and c2.get('served') is False
                 and c2.get('rule') == 'R1' and c2.get('rule_label', '').startswith('zone déjà couverte')
                 and c2.get('reason') == 'nearest base 8.2 km < 13 km: direct RTK wins outright',
                 'cellule de la couverture occupée par un rover replié', json.dumps(c2))
        verifier(c3.get('sources') == ['rovers'] and c3.get('rovers_served') == 1 and c3.get('served') is True
                 and c3.get('rule') == 'R2' and c3.get('centre_lat') == 47.1 and c3.get('centre_lon') == -1.5
                 and c3.get('staid') == 1234 and c3.get('nearest_km') == 9.1
                 and c3.get('reason') == 'homogeneous UM980 at 18.4 km (2 + 1 backup)',
                 'cellule d\'un rover servi, hors couverture', json.dumps(c3))
        verifier(all(c.get('running') is None and c.get('running_reason') for c in cells.values())
                 and js.get('running') is None and 'journal' in js.get('running_reason', ''),
                 'aucun état « en marche » inventé (null et sa raison)')
        verifier(js.get('rovers') == {'total': 3, 'placed': 2, 'no_position': 1, 'decide_unavailable': 0,
                                      'not_decided_limit': 0}, 'rovers : 3 sur le VBS, 2 placés, 1 sans position',
                 json.dumps(js.get('rovers')))
        verifier(js.get('decide_error') is None and js.get('decide_available') is True and js.get('tiles') == 'hex'
                 and js.get('boundary_reserve_m') == 300, 'vbsd disponible, forme hex, réserve 300 m')
        brut = json.dumps(js)
        verifier('47.123456' not in brut and '45.012345' not in brut and '-1.512345' not in brut
                 and '47.12' not in brut, 'aucune position de rover dans la réponse')
        verifier(nappels() == 2, 'vbsd lancé deux fois (deux rovers placés)', str(nappels()))
        verifier(js.get('cache', {}).get('decided_now') == 2 and js['cache'].get('entries') == 2,
                 'deux décisions rangées', json.dumps(js.get('cache')))

        print('== 4 bis. distance au centre de la cellule')
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers', jeton=lect)
        js = js or {}
        rv = {r['caster_id']: r for r in js.get('rovers', [])}
        d1 = round(dist_km(47.123456, -1.512345, 47.1, -1.5), 1)
        d2 = round(dist_km(45.012345, 2.012345, 45.0, 2.0), 1)
        verifier(st == 200 and set(rv) == {9301, 9302, 9303}, 'rovers : les trois sessions ouvertes du VBS',
                 f'{st} {sorted(rv)}')
        r1, r2, r3 = rv.get(9301, {}), rv.get(9302, {}), rv.get(9303, {})
        verifier(r1.get('tile') == 'H0100C0200' and r1.get('vbs_active') is True and r1.get('cell_served') is True
                 and r1.get('rule') == 'R2' and r1.get('centre_distance_km') == d1
                 and r1.get('centre_distance_reason') is None, f'rover servi : {d1} km du centre', json.dumps(r1))
        verifier(r2.get('tile') == 'H0001C0002' and r2.get('vbs_active') is False and r2.get('cell_served') is False
                 and r2.get('centre_distance_km') == d2, f'rover replié : {d2} km du centre', json.dumps(r2))
        verifier(r3.get('tile') is None and r3.get('centre_distance_km') is None
                 and 'GGA' in (r3.get('centre_distance_reason') or ''), 'rover sans position : null et raison',
                 json.dumps(r3))
        verifier(js.get('served_centre_distance') == {'rovers': 1, 'median_km': d1, 'max_km': d1},
                 'médiane des rovers servis seulement', json.dumps(js.get('served_centre_distance')))
        verifier(js.get('boundary_reserve_m') == 300 and '300 m' in js.get('boundary_reserve_note', ''),
                 'réserve de 300 m près des frontières')
        brut = json.dumps(js)
        verifier('47.12' not in brut and '45.01' not in brut and '-1.51' not in brut,
                 'aucune position de rover dans la réponse')
        st, _ = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers')
        verifier(st == 401, 'rovers sans compte : 401', f'{st}')
        verifier(r1.get('fallback') is None, 'rover servi : pas de cause de repli')
        f2 = r2.get('fallback') or {}
        verifier(f2.get('cause') == 'vbsd_rule' and f2.get('rule') == 'R1'
                 and f2.get('reason') == 'nearest base 8.2 km < 13 km: direct RTK wins outright'
                 and (f2.get('rule_label') or '').startswith('zone déjà couverte') and f2.get('nearest_base_km') is None,
                 'rover replié : règle R1 de vbsd et son motif d\'origine', json.dumps(f2))
        verifier((r3.get('fallback') or {}).get('cause') == 'no_position', 'rover sans position : cause « no_position »')
        verifier(js.get('window') == {'min_km': 13.0, 'max_km': 60.0, 'hysteresis_m': 500.0}
                 and js.get('window_reason') is None, 'fenêtre du caster lue', json.dumps(js.get('window')))
        verifier(js.get('vbsd_reachable') is True and serveur.vu == 1, 'vbsd joignable (une connexion d\'essai)',
                 f'{js.get("vbsd_reachable")} {serveur.vu}')
        cnt = js.get('fallback_counts', {})
        verifier(cnt.get('vbsd_rule') == 1 and cnt.get('no_position') == 1 and sum(cnt.values()) == 2
                 and js.get('fallback_by_rule') == {'R1': 1} and 'journal' in js.get('fallback_limits', ''),
                 'comptes par cause et par règle, limites dites', json.dumps(cnt))
        avant = nappels()

        print('== 5. cache')
        st, js = requete(h.port, 'GET', CELLS, jeton=lect)
        verifier(avant == 2, 'distance : décisions reprises du cache', str(avant))
        verifier(st == 200 and nappels() == 2 and js['cache']['from_cache'] == 2 and js['cache']['decided_now'] == 0,
                 'deuxième lecture : rien de relancé', json.dumps((js or {}).get('cache')))
        fichiers()
        st, js = requete(h.port, 'GET', CELLS, jeton=lect)
        verifier(st == 200 and nappels() == 4 and js['cache']['decided_now'] == 2,
                 'fichiers de vbsd changés : décisions refaites', f'{nappels()} {json.dumps((js or {}).get("cache"))}')

        print('== 6. vbsd en échec')
        (vbsdir / 'panne').write_text('')
        fichiers()
        avant = nappels()
        st, js = requete(h.port, 'GET', CELLS, jeton=lect)
        js = js or {}
        cells = {c['tile']: c for c in js.get('cells', [])}
        verifier(st == 200 and js.get('rovers', {}).get('decide_unavailable') == 2
                 and js['rovers'].get('placed') == 0, 'vbsd en échec : deux rovers non décidés', json.dumps(js.get('rovers')))
        verifier(nappels() == avant + 1, 'un seul appel en échec, pas de relance pour chaque rover', str(nappels() - avant))
        verifier('cannot read file' in (js.get('decide_error') or ''), 'erreur de vbsd citée', str(js.get('decide_error')))
        verifier(set(cells) == {'H0001C0001', 'H0001C0002'} and cells['H0001C0002'].get('occupied') is False,
                 'seules les cellules de la couverture, sans occupation devinée', json.dumps(sorted(cells)))
        (vbsdir / 'panne').unlink()
        fichiers()
        st, js = requete(h.port, 'GET', CELLS, jeton=lect)
        verifier(st == 200 and js['rovers']['placed'] == 2, 'vbsd rétabli : rovers placés')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        n = js.get('cache_entries')
        verifier(st == 200 and n == 2, 'réglage : deux décisions gardées', json.dumps(js))

        print('== 6 bis. fenêtre du caster et vbsd injoignable')
        q("INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, lat, lon, vbs_active, distance_km)"
          " VALUES (9306, 'client', 'VBS', now(), now(), 45.2, 2.2, false, 8.0),"
          " (9307, 'client', 'VBS', now(), now(), 45.3, 2.3, false, 75.0),"
          " (9308, 'client', 'VBS', now(), now(), 47.5, -1.4, false, 25.0)")
        q("UPDATE sessions SET distance_km = 20.0 WHERE caster_id = 9302")
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers', jeton=lect)
        rv = {r['caster_id']: (r.get('fallback') or {}) for r in (js or {}).get('rovers', [])}
        verifier(rv.get(9306, {}).get('cause') == 'window_below_min' and rv[9306].get('nearest_base_km') == 8.0,
                 'base à 8 km : sous vbs_min_km', json.dumps(rv.get(9306)))
        verifier(rv.get(9307, {}).get('cause') == 'window_above_max', 'base à 75 km : au-delà de vbs_max_km',
                 json.dumps(rv.get(9307)))
        verifier(rv.get(9308, {}).get('cause') == 'servable_not_served' and rv[9308].get('rule') is None,
                 'cellule servie par --decide, rover non servi : cause dite, sans règle inventée', json.dumps(rv.get(9308)))
        verifier(rv.get(9302, {}).get('cause') == 'vbsd_rule', 'base à 20 km (dans la fenêtre) : règle de vbsd')
        verifier(serveur.vu == 1, 'sonde gardée 30 s : pas de nouvelle connexion', str(serveur.vu))
        serveur.arreter()
        time.sleep(31)
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers', jeton=lect)
        rv = {r['caster_id']: (r.get('fallback') or {}) for r in (js or {}).get('rovers', [])}
        verifier(js.get('vbsd_reachable') is False, 'faux vbsd arrêté : injoignable', str(js.get('vbsd_reachable')))
        verifier(rv.get(9302, {}).get('cause') == 'vbsd_unreachable' and rv.get(9308, {}).get('cause') == 'vbsd_unreachable'
                 and rv.get(9306, {}).get('cause') == 'window_below_min' and rv.get(9303, {}).get('cause') == 'no_position',
                 'injoignable : seuls les rovers dans la fenêtre changent de cause', json.dumps(rv))
        bloc.unlink()
        st, js = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers', jeton=lect)
        rv = {r['caster_id']: (r.get('fallback') or {}) for r in (js or {}).get('rovers', [])}
        verifier(js.get('window') is None and 'introuvable' in (js.get('window_reason') or '')
                 and js.get('vbsd_reachable') is None and rv.get(9306, {}).get('cause') == 'vbsd_rule',
                 'bloc « vbs: » absent : fenêtre inconnue (dite), règle de vbsd', json.dumps(rv.get(9306)))

        print('== 7. éteindre vide le cache')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        n = js.get('cache_entries')
        verifier(st == 200 and n >= 2, 'des décisions sont gardées avant extinction', json.dumps(js))
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False and js['cache_entries'] == 0, 'réglage éteint, cache vide',
                 json.dumps(js))
        verifier(q("SELECT details->>'erased_cache_entries' FROM moderation_log WHERE action = 'vbs_vigie_off'") == str(n),
                 'extinction journalisée avec le nombre effacé')
        avant = nappels()
        st, js = requete(h.port, 'GET', CELLS, jeton=admin)
        st2, _ = requete(h.port, 'GET', '/api/v1/vbs/vigie/rovers', jeton=admin)
        verifier(st == 403 and st2 == 403 and nappels() == avant, 'éteint : 403, vbsd plus lancé', f'{st} {st2}')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'vbs:vigie'")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
        st, js = requete(h.port, 'GET', CELLS, jeton=admin)
        verifier(st == 403, 'valeur illisible : 403', f'{st}')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('vigie du VBS : réglage allumé' in texte, 'journal : allumage noté')
    verifier('décisions gardées en mémoire effacées' in texte, 'journal : extinction notée')
    verifier('47.123456' not in texte and '45.012345' not in texte and '47.12' not in texte,
             'journal : aucune position de rover')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-vigie-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_vigie : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
