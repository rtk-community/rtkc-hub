#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Lecture honnête de la carte de couverture VBS (GET /api/v1/vbs/coverage/assessment, src/vbs_couverture.c,
propre au hub C), de bout en bout : le hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1.

Les tuiles sont écrites en base comme les écrirait la boucle de couverture de mh-poller (aucun vbsd
réel ici : un faux programme qui n'est jamais appelé). On vérifie :

  1. âge : un calcul de 29 jours est périmé et montré comme ancien calcul ; refait à l'instant, il ne
     l'est plus ; le seuil suit VBS_COVERAGE_STALE_H ; une valeur hors bornes empêche le démarrage ;
     vbsd absent : ancien calcul même récent ; droits (sans compte : 401) ; la route Rust
     GET /api/v1/vbs/coverage est inchangée (mêmes clés) ;
  2. bases du calcul : état lu dans la table des bases (active, muette depuis plus de VBS_LIVE_AFTER_S,
     archivée, disparue) ; une station virtuelle dont aucune base du calcul n'est active n'est plus
     couverte ; une base qui redevient active la rend à nouveau ;
  3. portée : une tuile à plus de VBS_COVERAGE_MAX_KM (28 km par défaut) de toute base active est hors
     couverture, avec sa distance ; réglée à 50 km, elle redevient couverte ; hors bornes, refus de démarrer.

  tools/base_jetable.sh python3 -I tools/essai_vbs_couverture.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
ECHECS = []
R = '/api/v1/vbs/coverage/assessment'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def tuile(nom, lat, lon, servie, raison, proche, maitre=None, grappe=None, il_y_a='0 s'):
    """Ligne de vbs_coverage telle que l'écrit la boucle de couverture (vbs.c, compute)."""
    g = json.dumps(grappe or []).replace("'", "''")
    m = 'NULL' if maitre is None else f"'{maitre}'"
    return (f"('{nom}', {lat}, {lon}, {str(servie).lower()}, '{raison[:2]}', '{raison}', {proche}, {m}, '{g}'::jsonb,"
            f" now() - interval '{il_y_a}')")


def ecrire_tuiles(q, lignes):
    q('DELETE FROM vbs_coverage')
    q('INSERT INTO vbs_coverage (tile, clat, clon, served, rule, reason, nearest_km, master, cluster, computed_at)'
      ' VALUES ' + ', '.join(lignes))


def statuts(js):
    return {t['tile']: (t['status'], t.get('why')) for t in js.get('tiles', [])}


def lancer(binaire, base_url, racine, db, extra):
    racine.mkdir(parents=True, exist_ok=True)
    moteur = racine / 'vbsd'
    moteur.write_text('#!/bin/sh\necho "faux vbsd : jamais appelé par cet essai" >&2\nexit 2\n')
    moteur.chmod(0o700)
    env = {'ADMIN_PASSWORD': ADMIN, 'VBS_ENABLE': '1', 'VBS_MOUNTPOINT': 'VBS', 'VBSD_BIN': str(moteur)}
    env.update(extra)
    return socle.Hub(binaire, base_url, db, racine / 'hub', env), moteur


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsc')
    q = lambda sql: socle.psql(base_url, 'essai_vbsc', sql)  # noqa: E731
    h, moteur = lancer(binaire, base_url, racine, 'essai_vbsc', {})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')

        print('== 1. âge du calcul et état de vbsd')
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['computed_at'] is None and js['age_s'] is None and js['stale'] is False
                 and js['tiles'] == [], 'aucun calcul : ni date ni âge, rien de périmé', json.dumps(js))
        vieux = [tuile('A', 45.0, 4.0, True, 'R2 SERVE: homogeneous', 5.0, 'B1',
                       [{'mp': 'B1', 'role': 'master'}], il_y_a='29 days'),
                 tuile('B', 45.1, 4.1, False, 'R1 404: already covered', 3.0, il_y_a='29 days'),
                 tuile('C', 46.0, 5.0, False, 'R1 404: no bases in range', 0, il_y_a='29 days')]
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, last_seen_at) VALUES"
          " ('B1', 'local', 'active', 'FRA', 45.02, 4.02, now())")
        ecrire_tuiles(q, vieux)
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['stale'] is True and js['historical'] is True and js['stale_after_s'] == 43200
                 and 29 * 86400 - 60 < js['age_s'] < 29 * 86400 + 60, 'calcul de 29 jours : périmé (seuil 12 h)',
                 json.dumps({k: js.get(k) for k in ('stale', 'historical', 'age_s', 'stale_after_s')}))
        verifier(js['engine'] == 'not_observed', 'faux vbsd sans flux ni rapport : « pas vu en marche »', js['engine'])
        verifier(statuts(js) == {'A': ('vbs', None), 'B': ('near', None), 'C': ('out', None)},
                 'statuts de vbsd gardés', json.dumps(statuts(js)))
        st, cov = requete(h.port, 'GET', '/api/v1/vbs/coverage', jeton=admin)
        verifier(st == 200 and set(cov) == {'computed_at', 'tiles'} and len(cov['tiles']) == 3
                 and set(cov['tiles'][0]) == {'tile', 'clat', 'clon', 'h', 'staid', 'served', 'rule', 'reason',
                                              'nearest_km', 'family', 'master', 'naux', 'longest_km', 'inside_hull'},
                 'route Rust /api/v1/vbs/coverage inchangée', json.dumps(cov)[:300])
        q("UPDATE vbs_coverage SET computed_at = now()")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['stale'] is False and js['historical'] is False and js['age_s'] < 60,
                 'refait à l\'instant : ni périmé ni ancien', json.dumps(js)[:300])

        print('== 2. bases du calcul')
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, last_seen_at) VALUES"
          " ('ACT', 'local', 'active', 'FRA', 45.01, 4.01, now() - interval '5 seconds'),"
          " ('MUE', 'local', 'active', 'FRA', 45.11, 4.11, now() - interval '2 hours'),"
          " ('ARC', 'local', 'archived', 'FRA', 45.21, 4.21, now() - interval '5 seconds')")
        ecrire_tuiles(q, [
            tuile('V1', 45.0, 4.0, True, 'R2 SERVE: homogeneous', 2.0, 'ACT',
                  [{'mp': 'ACT', 'role': 'master'}, {'mp': 'MUE', 'role': 'aux'}]),
            tuile('V2', 45.1, 4.1, True, 'R2 SERVE: homogeneous', 2.0, 'MUE',
                  [{'mp': 'MUE', 'role': 'master'}, {'mp': 'ARC', 'role': 'aux'}, {'mp': 'PARTIE', 'role': 'aux'}]),
            tuile('N1', 45.2, 4.2, False, 'R1 404: already covered', 2.0)])
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and statuts(js) == {'V1': ('vbs', None), 'V2': ('near', 'bases_inactive'), 'N1': ('near', None)},
                 'grappe muette et archivée : plus couverte ; grappe avec une base active : gardée',
                 json.dumps(statuts(js)))
        etats = {b['mp']: (b['state'], b['tiles']) for b in js.get('bases', [])}
        verifier(etats == {'ACT': ('active', 1), 'MUE': ('silent', 2), 'ARC': ('archived', 1), 'PARTIE': ('unknown', 1)},
                 'bases du calcul et leur état', json.dumps(etats))
        pos = {b['mp']: (b['lat'], b['lon']) for b in js.get('bases', [])}
        verifier(pos.get('ARC') == (45.21, 4.21) and pos.get('PARTIE') == (None, None),
                 'position de la table ; aucune position inventée pour une base disparue', json.dumps(pos))
        q("UPDATE bases SET last_seen_at = now() WHERE mountpoint = 'MUE'")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and statuts(js).get('V2') == ('vbs', None), 'base revenue : station virtuelle rendue',
                 json.dumps(statuts(js)))

        print('== 3. portée')
        # ACT seule active, en (45,01 ; 4,01) : 0,3° plus au nord ≈ 33 km, 0,15° ≈ 17 km.
        q("UPDATE bases SET state = 'archived' WHERE mountpoint IN ('MUE', 'B1')")
        ecrire_tuiles(q, [
            tuile('PRES', 45.16, 4.01, True, 'R2 SERVE: homogeneous', 15.0, 'ACT', [{'mp': 'ACT', 'role': 'master'}]),
            tuile('LOIN', 45.31, 4.01, True, 'R2 SERVE: homogeneous', 32.0, 'ACT', [{'mp': 'ACT', 'role': 'master'}]),
            tuile('LARGE', 47.0, 6.0, False, 'R1 404: already covered', 260.0)])
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['max_km'] == 28 and statuts(js) == {
            'PRES': ('vbs', None), 'LOIN': ('out', 'too_far'), 'LARGE': ('out', 'too_far')},
            'portée 28 km : à 33 km et à 256 km hors couverture, à 17 km servie', json.dumps(statuts(js)))
        km = {t['tile']: t['active_km'] for t in js.get('tiles', [])}
        verifier(abs(km.get('PRES', 0) - 16.7) < 0.5 and abs(km.get('LOIN', 0) - 33.4) < 0.5,
                 'distance à la base active la plus proche rendue', json.dumps(km))

        print('== 4. mer (fonds de carte du hub)')
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, last_seen_at) VALUES"
          " ('MTP', 'local', 'active', 'FRA', 43.53, 3.93, now())")
        grappe = [{'mp': 'MTP', 'role': 'master'}]
        ecrire_tuiles(q, [
            tuile('GOLFE', 43.33, 3.95, True, 'R2 SERVE', 22.0, 'MTP', grappe),
            tuile('TERRE', 43.65, 3.85, True, 'R2 SERVE', 5.0, 'MTP', grappe),
            tuile('COTE', 43.40, 3.70, True, 'R2 SERVE', 25.0, 'MTP', grappe)])
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['sea_mask'] is True and statuts(js) == {
            'GOLFE': ('near', 'sea'), 'TERRE': ('vbs', None), 'COTE': ('vbs', None)},
            'golfe du Lion : plus de station virtuelle ; terre et côte gardées', json.dumps(statuts(js)))

        moteur.unlink()
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['engine'] == 'missing' and js['historical'] is True and js['stale'] is False,
                 'vbsd absent : ancien calcul même récent', json.dumps(js)[:300])
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)

    # Seuil réglable : 2 h ; un calcul de 3 h est alors périmé.
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsc2')
    q2 = lambda sql: socle.psql(base_url, 'essai_vbsc2', sql)  # noqa: E731
    h, _ = lancer(binaire, base_url, racine / 'b', 'essai_vbsc2', {'VBS_COVERAGE_STALE_H': '2', 'VBS_COVERAGE_MAX_KM': '50'})
    try:
        verifier(h.attendre(), 'le hub démarre (VBS_COVERAGE_STALE_H=2)')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        ecrire_tuiles(q2, [tuile('A', 45.0, 4.0, False, 'R1 404: already covered', 3.0, il_y_a='3 hours')])
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['stale_after_s'] == 7200 and js['stale'] is True,
                 'VBS_COVERAGE_STALE_H=2 : calcul de 3 h périmé', json.dumps(js)[:300])
        q2("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, last_seen_at) VALUES"
           " ('ACT', 'local', 'active', 'FRA', 45.01, 4.01, now())")
        ecrire_tuiles(q2, [tuile('LOIN', 45.31, 4.01, True, 'R2 SERVE', 32.0, 'ACT', [{'mp': 'ACT', 'role': 'master'}])])
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['max_km'] == 50 and statuts(js) == {'LOIN': ('vbs', None)},
                 'VBS_COVERAGE_MAX_KM=50 : tuile à 33 km servie', json.dumps(js)[:300])
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre (seuil réglé)', f'code {rc}')
    for var, mauvais in (('VBS_COVERAGE_STALE_H', '0'), ('VBS_COVERAGE_STALE_H', '-3'), ('VBS_COVERAGE_STALE_H', '9000'),
                         ('VBS_COVERAGE_STALE_H', 'douze'), ('VBS_COVERAGE_MAX_KM', '0'), ('VBS_COVERAGE_MAX_KM', '501'),
                         ('VBS_COVERAGE_MAX_KM', 'nan')):
        h, _ = lancer(binaire, base_url, racine / f'c{var}{mauvais}', 'essai_vbsc2', {var: mauvais})
        demarre = h.attendre()
        rc = h.arreter()
        nomme = mauvais == 'douze' or var in h.texte()
        verifier(not demarre and nomme, f'{var}={mauvais} : démarrage refusé', f'démarré={demarre} code={rc}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-couverture-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_couverture : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
