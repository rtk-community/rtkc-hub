#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Hauteur des rovers au-dessus du sol d'après les tuiles SRTM (`agl_m` de GET /api/v1/rovers/motion,
src/srtm.c et src/routes_rovers_mouvement.c, propres au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec MH_SRTM_DIR vers un
dossier de tuiles fabriqué ici :
  - N31W008.hgt : VRAIES DONNÉES, l'extrait de 32 × 32 points de la tuile SRTM1 du Toubkal
    (tests/donnees/srtm, origine dans LISEZMOI.md) replacé à sa place dans une tuile creuse de taille
    exacte ; un point vide SYNTHÉTIQUE posé loin de l'extrait ;
  - N45W004.hgt : SYNTHÉTIQUE, fond de mer à -4 000 m partout (comme les tuiles Terrain Tiles en mer) ;
  - N46W004.hgt : SYNTHÉTIQUE, mauvaise taille ;
  - N43E005.hgt : SYNTHÉTIQUE, fond à -50 m partout (rade de Marseille : milieu « inconnu » à moins de
    4 km de la côte).
On vérifie :
  1. éteint par défaut (même mouvement allumé) : agl_m nul, raison « eteint », aucun fichier lu ;
  2. droits et corps : personnel pour lire (sans le chemin du dossier), administrateur pour régler
     (avec le chemin) ; corps inconnu ou mal typé refusé, rien d'écrit ;
  3. allumé (journal de modération, une fois) : sommet du Toubkal (valeur de l'oracle), drone sur un
     nœud, tuile absente, point vide, mauvaise taille, sans altitude, sans position, mer, côte
     incertaine ;
  4. mouvement éteint : aucun rover, rien de lu ;
  5. éteint de nouveau : raison « eteint », extinction journalisée, aucune table nouvelle ;
     valeur illisible : éteint, signalé ;
  6. sans MH_SRTM_DIR : raison « dossier_absent » ; MH_SRTM_DIR relatif : démarrage refusé ;
  7. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_rovers_agl.py --c build/mh-backoffice-san --extrait tests/donnees/srtm

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import shutil
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0005'
ECHECS = []
R = '/api/v1/rovers'
N1, N3 = 3601, 1201


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def tables(q):
    return q("SELECT string_agg(tablename, ',' ORDER BY tablename) FROM pg_tables WHERE schemaname = 'public'")


def tuiles(dossier, extrait):
    """Fabrique le dossier des tuiles (voir l'en-tête)."""
    dossier.mkdir(parents=True)
    ex = (extrait / 'N31W008_toubkal_r3368_c290_32x32.bin').read_bytes()
    assert len(ex) == 2 * 32 * 32
    with open(dossier / 'N31W008.hgt', 'wb') as f:
        f.truncate(2 * N1 * N1)
        for r in range(32):
            f.seek(2 * ((3368 + r) * N1 + 290))
            f.write(ex[64 * r:64 * (r + 1)])
        # Synthétique : point vide en (ligne 100, colonne 100).
        f.seek(2 * (100 * N1 + 100))
        f.write(struct.pack('>h', -32768))
    (dossier / 'N45W004.hgt').write_bytes(struct.pack('>h', -4000) * (N3 * N3))
    (dossier / 'N46W004.hgt').write_bytes(b'\0' * (2 * N3 * N3 - 2))
    (dossier / 'N43E005.hgt').write_bytes(struct.pack('>h', -50) * (N3 * N3))
    (dossier / 'lisez-moi.txt').write_text('pas une tuile\n')


def jouer(binaire, base_url, racine, extrait):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_agl')
    q = lambda sql: socle.psql(base_url, 'essai_agl', sql)  # noqa: E731
    srtm = racine / 'srtm'
    tuiles(srtm, extrait)
    h = socle.Hub(binaire, base_url, 'essai_agl', racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'MH_SRTM_DIR': str(srtm)})
    try:
        verifier(h.attendre(), 'le hub démarre')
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
        # 9201 sommet du Toubkal à 4 160 m ; 9202 drone sur un nœud (3 910 m au sol) à 4 010 m ;
        # 9203 Paris (tuile absente) ; 9204 point vide ; 9205 tuile de mauvaise taille ; 9206 sans
        # altitude ; 9207 sans position ; 9208 golfe de Gascogne (mer, fond à -4 000 m), 2 m ;
        # 9209 rade de Marseille (milieu inconnu près de la côte, fond à -50 m).
        vide_lat, vide_lon = 32 - 100.5 / 3600, -8 + 100.5 / 3600
        q("INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at, lat, lon)"
          " VALUES"
          " (9201, 'client', 'ATLAS', '203.0.113.21', 'NTRIP EssaiRover/1', now() - interval '1 hour', now(),"
          "  31.0596, -7.9156),"
          " (9202, 'client', 'ATLAS', '203.0.113.22', 'NTRIP EssaiRover/1', now() - interval '2 hours', now(),"
          "  31.0575, -7.915),"
          " (9203, 'client', 'PARIS', '203.0.113.23', 'NTRIP EssaiRover/1', now() - interval '3 hours', now(),"
          "  48.86, 2.35),"
          f" (9204, 'client', 'ATLAS', '203.0.113.24', 'NTRIP EssaiRover/1', now() - interval '4 hours', now(),"
          f"  {vide_lat!r}, {vide_lon!r}),"
          " (9205, 'client', 'BREST', '203.0.113.25', 'NTRIP EssaiRover/1', now() - interval '5 hours', now(),"
          "  46.5, -3.5),"
          " (9206, 'client', 'ATLAS', '203.0.113.26', 'NTRIP EssaiRover/1', now() - interval '6 hours', now(),"
          "  31.06, -7.915),"
          " (9207, 'client', 'ATLAS', '203.0.113.27', 'NTRIP EssaiRover/1', now() - interval '7 hours', now(),"
          "  null, null),"
          " (9208, 'client', 'BREST', '203.0.113.28', 'NTRIP EssaiRover/1', now() - interval '8 hours', now(),"
          "  45.5, -3.5),"
          " (9209, 'client', 'MARS', '203.0.113.29', 'NTRIP EssaiRover/1', now() - interval '9 hours', now(),"
          "  43.24, 5.33)")
        ids = dict(l.split('|') for l in q("SELECT caster_id || '|' || id FROM sessions").splitlines())
        s = {k: ids[str(9200 + k)] for k in range(1, 10)}
        q(f"INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_alt, speed_ms) VALUES"
          f" ({s[1]}, 'statique', 'statique', 4, 4160.0, 0.0),"
          f" ({s[2]}, 'drone', 'drone', 4, 4010.0, 5.0),"
          f" ({s[3]}, 'vehicule', 'vehicule', 4, 35.0, 10.0),"
          f" ({s[4]}, 'pieton', 'pieton', 4, 3000.0, 1.0),"
          f" ({s[5]}, 'statique', 'statique', 1, 5.0, 0.0),"
          f" ({s[6]}, 'pieton', 'pieton', 4, null, 1.0),"
          f" ({s[7]}, 'pieton', 'pieton', 4, 100.0, 1.0),"
          f" ({s[8]}, 'statique', 'statique', 1, 2.0, 0.1),"
          f" ({s[9]}, 'statique', 'statique', 1, 3.0, 0.1)")
        avant = tables(q)

        def rovers(jeton=lect):
            st, js = requete(h.port, 'GET', R + '/motion', jeton=jeton)
            return st, js, {str(x['session_id']): x for x in (js or {}).get('rovers', [])}

        print('== 1. éteint par défaut')
        st, js = requete(h.port, 'GET', R + '/agl/settings', jeton=lect)
        verifier(st == 200 and js and js['enabled'] is False and js['origin'] == 'defaut'
                 and js['default_enabled'] is False and js['setting_unreadable'] is False and js['kept_days'] == 0
                 and js['dir_configured'] is True and js['dir'] is None and js['tiles'] == 3
                 and 'SRTM' in js['source'] and 'U.S. Geological Survey' in js['credit']
                 and 'Copernicus' in js['credit'] and js['cache_tiles_max'] == 16,
                 'réglage : éteint ; lecteur : sans chemin ; 3 tuiles valides', json.dumps(js))
        st, js = requete(h.port, 'GET', R + '/agl/settings', jeton=admin)
        verifier(st == 200 and js['dir'] == str(srtm), 'administrateur : chemin du dossier', json.dumps(js))
        requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True}, jeton=admin)
        st, js, rv = rovers()
        verifier(st == 200 and js['enabled'] is True and js['agl_enabled'] is False and len(rv) == 9,
                 'mouvement allumé, hauteur éteinte : 9 rovers', json.dumps(js)[:400])
        verifier(all(x['agl_m'] is None and x['agl_ground_m'] is None and x['agl_reason'] == 'eteint'
                     for x in rv.values()), 'hauteur éteinte : agl_m nul, raison « eteint »',
                 json.dumps(list(rv.values()))[:400])

        print('== 2. droits et corps')
        st, _ = requete(h.port, 'GET', R + '/agl/settings')
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/agl/settings', {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/agl/settings', {'enabled': True, 'dir': '/etc'}, jeton=admin)
        verifier(st == 400, 'champ inconnu (dossier) refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/agl/settings', {'enabled': 1}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'rovers:agl'") == '0', 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R + '/agl/settings', {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        requete(h.port, 'PUT', R + '/agl/settings', {'enabled': True}, jeton=admin)
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rovers_agl_on'") == '1',
                 'allumage journalisé une fois (journal de modération)')
        st, js, rv = rovers()
        verifier(st == 200 and js['agl_enabled'] is True, 'mouvement : agl_enabled vrai', json.dumps(js)[:200])
        a = rv.get(s[1], {})
        # Oracle (tests/donnees/srtm/oracle.py, tuile entière) : 4 117,1248 m au sommet.
        verifier(a.get('agl_ground_m') == 4117.1 and a.get('agl_m') == 42.9 and a.get('agl_reason') is None
                 and a.get('alt_m') == 4160.0, 'Toubkal : sol 4 117,1 m (oracle), 42,9 m au-dessus', json.dumps(a))
        b = rv.get(s[2], {})
        verifier(b.get('medium') == 'air' and b.get('agl_ground_m') == 3910.0 and b.get('agl_m') == 100.0,
                 'drone sur un nœud : 100,0 m au-dessus du sol', json.dumps(b))
        for k, raison, quoi in ((3, 'tuile_absente', 'Paris : tuile absente'),
                                (4, 'point_vide', 'point vide (synthétique)'),
                                (5, 'tuile_illisible', 'tuile de mauvaise taille (synthétique)'),
                                (6, 'pas_d_altitude', 'sans altitude GGA'),
                                (7, 'pas_de_position', 'sans position')):
            x = rv.get(s[k], {})
            verifier(x.get('agl_m') is None and x.get('agl_ground_m') is None and x.get('agl_reason') == raison,
                     f'{quoi} : agl_m nul, raison « {raison} »', json.dumps(x))
        m = rv.get(s[8], {})
        verifier(m.get('medium') == 'mer' and m.get('agl_ground_m') == 0.0 and m.get('agl_m') == 2.0,
                 'mer (fond synthétique à -4 000 m) : sol = surface, 2,0 m', json.dumps(m))
        x = rv.get(s[9], {})
        verifier(x.get('medium') == 'inconnu' and x.get('agl_m') is None and x.get('agl_reason') == 'cote_incertaine',
                 'près d\'une côte, sol sous la mer (synthétique) : pas de chiffre, « cote_incertaine »', json.dumps(x))

        print('== 4. mouvement éteint')
        requete(h.port, 'PUT', R + '/motion/settings', {'enabled': False}, jeton=admin)
        st, js, rv = rovers()
        verifier(st == 200 and js['rovers'] == [] and js['agl_enabled'] is False,
                 'mouvement éteint : aucun rover, hauteur non calculée', json.dumps(js)[:200])
        requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True}, jeton=admin)

        print('== 5. éteint de nouveau')
        st, js = requete(h.port, 'PUT', R + '/agl/settings', {'enabled': False}, jeton=admin)
        verifier(st == 200 and js['enabled'] is False, 'réglage éteint')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rovers_agl_off'") == '1',
                 'extinction journalisée')
        st, js, rv = rovers()
        verifier(all(x['agl_m'] is None and x['agl_reason'] == 'eteint' for x in rv.values()) and len(rv) == 9,
                 'éteint : plus de hauteur')
        verifier(tables(q) == avant, 'aucune table nouvelle : rien n\'est gardé')
        verifier(q("SELECT string_agg(key, ',' ORDER BY key) FROM settings WHERE key LIKE 'rovers:%'")
                 == 'rovers:agl,rovers:mouvement', 'en base : les réglages seulement')
        q("UPDATE settings SET value = '{\"enabled\": 1}' WHERE key = 'rovers:agl'")
        st, js = requete(h.port, 'GET', R + '/agl/settings', jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
        st, js, rv = rovers()
        verifier(js['agl_enabled'] is False and all(x['agl_reason'] == 'eteint' for x in rv.values()),
                 'valeur illisible : hauteur non calculée')
        q("UPDATE settings SET value = '{\"enabled\": true}' WHERE key = 'rovers:agl'")
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()

    print('== 6. sans dossier de tuiles')
    h2 = socle.Hub(binaire, base_url, 'essai_agl', racine / 'hub2', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h2.attendre(), 'le hub démarre sans MH_SRTM_DIR')
        st, js = requete(h2.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        st, js = requete(h2.port, 'GET', R + '/agl/settings', jeton=admin)
        verifier(st == 200 and js['enabled'] is True and js['dir_configured'] is False and js['dir'] is None
                 and js['tiles'] is None, 'réglage allumé, aucun dossier', json.dumps(js))
        st, js = requete(h2.port, 'GET', R + '/motion', jeton=admin)
        rv = {str(x['session_id']): x for x in (js or {}).get('rovers', [])}
        verifier(rv.get(s[1], {}).get('agl_reason') == 'dossier_absent' and rv[s[1]]['agl_m'] is None,
                 'sans dossier : raison « dossier_absent »', json.dumps(rv.get(s[1])))
    finally:
        rc = h2.arreter()
    verifier(rc == 0, 'arrêt propre (sans dossier)', f'code {rc}')
    texte += h2.texte()
    h3 = socle.Hub(binaire, base_url, 'essai_agl', racine / 'hub3', {'ADMIN_PASSWORD': ADMIN, 'MH_SRTM_DIR': 'srtm'})
    try:
        verifier(h3.attendre(delai=30) is False and 'MH_SRTM_DIR : chemin absolu' in h3.texte(),
                 'MH_SRTM_DIR relatif : démarrage refusé, raison écrite')
    finally:
        h3.arreter()

    print('== 7. journal')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('hauteur des rovers au-dessus du sol (SRTM) : réglage allumé' in texte, 'journal : allumage noté')
    verifier('hauteur des rovers au-dessus du sol (SRTM) : réglage éteint' in texte, 'journal : extinction notée')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--extrait', required=True, help='tests/donnees/srtm')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-rovers-agl-'))
    try:
        jouer(Path(args.c).resolve(), base_url, racine, Path(args.extrait).resolve())
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_rovers_agl : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
