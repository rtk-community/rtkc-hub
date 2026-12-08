#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Modèles d'altitude (src/raster.c, geoide.c, relief.c, altimetrie.c, alti_hub.c,
routes_altimetrie.c ; propres au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec MH_ALTI_DIR vers
un dossier racine fabriqué ici :
  geoide/fr_ign_RAF20.tif       VRAIES DONNÉES : extrait de RAF20 autour de Paris (IGN, Etalab 2.0,
  geoide/us_nga_egm08_25.tif    tests/donnees/altimetrie) ; extrait d'EGM2008 (NGA, domaine public) ;
  geoide/ma-grille.gtx          grille de l'administrateur : l'extrait de RAF20 en GTX ;
  glo30/, ign/                  SYNTHÉTIQUES (tools/alti_grilles.py synthetiques) : dalles au nom des
                                Copernicus GLO-30 et dalles IGN en Lambert-93, fonctions affines.
On vérifie :
  1. éteint par défaut : altitude des bases nulle, raison « eteint », geoid_enabled faux ;
  2. droits et refus : personnel pour lire (sans chemins), administrateur pour régler (avec
     chemins) ; opérateur refusé ; corps faux (clé inconnue, modèle inconnu, dossier qui sort de la
     racine, grille de l'administrateur sans nom) refusés, rien d'écrit ni de journalisé ;
  3. allumé (journal de modération une fois, avant et après) : Paris en automatique → RAF20 (valeur
     de PROJ `cct` sur la grille entière), Lyon et New York hors des extraits → raison, base sans
     position → raison ; modèle imposé EGM2008, EGM96 absent, grille de l'administrateur ;
  4. hauteur des rovers : relief automatique (IGN où une dalle couvre, sinon GLO-30, sinon raison),
     système d'altitude du sol, note « separation_absente » (le caster ne transmet pas le champ 11) ;
     géoïde du récepteur « ellipsoide » : ondulation RAF20 lue pour l'IGN, grille manquante nommée
     pour GLO-30 hors de l'extrait d'EGM2008 ;
  5. crédits des modèles actifs ; valeur gardée illisible : défauts, signalé ;
  6. sans MH_ALTI_DIR : raisons « dossier_absent » ; MH_ALTI_DIR relatif : démarrage refusé ;
  7. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_altimetrie.py --c build/mh-backoffice-san \\
      --extraits tests/donnees/altimetrie --synth build/alti-synth

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import math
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
MDP = 'MotDePasseFactice-0006'
ECHECS = []
A = '/api/v1/altimetry/settings'
R = '/api/v1/rovers'
# cct -d 9 +proj=vgridshift +grids=<grille entière> +multiplier=1 (PROJ 9.9), Paris (48,8566 ; 2,3522).
N_RAF20_PARIS = 43.791877488
N_EGM08_PARIS = 44.611694794


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def ecef(lat, lon, h):
    """GRS80/WGS84 (mêmes à 0,1 mm près ici)."""
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    p, l = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(p) ** 2)
    return ((n + h) * math.cos(p) * math.cos(l), (n + h) * math.cos(p) * math.sin(l), (n * (1 - e2) + h) * math.sin(p))


def gtx_bilineaire(chemin, lat, lon):
    """Calcul indépendant (Python) sur une grille GTX : pour l'ondulation RAF20 d'un point quelconque."""
    b = Path(chemin).read_bytes()
    lat0, lon0, dlat, dlon = struct.unpack('>4d', b[:32])
    nl, nc = struct.unpack('>2i', b[32:40])
    v = lambda i, j: struct.unpack('>f', b[40 + 4 * (i * nc + j):44 + 4 * (i * nc + j)])[0]  # noqa: E731
    fy, fx = (lat - lat0) / dlat, (lon - lon0) / dlon
    i, j = int(math.floor(fy)), int(math.floor(fx))
    ty, tx = fy - i, fx - j
    return ((1 - ty) * ((1 - tx) * v(i, j) + tx * v(i, j + 1)) + ty * ((1 - tx) * v(i + 1, j) + tx * v(i + 1, j + 1)))


def racine_alti(racine, extraits, synth):
    d = racine / 'alti'
    (d / 'geoide').mkdir(parents=True)
    shutil.copy(extraits / 'fr_ign_RAF20_paris.tif', d / 'geoide' / 'fr_ign_RAF20.tif')
    shutil.copy(extraits / 'us_nga_egm08_25_paris.tif', d / 'geoide' / 'us_nga_egm08_25.tif')
    shutil.copy(extraits / 'fr_ign_RAF20_paris.gtx', d / 'geoide' / 'ma-grille.gtx')
    shutil.copytree(synth / 'glo30', d / 'glo30')
    shutil.copytree(synth / 'ign', d / 'ign')
    return d


def jouer(binaire, base_url, racine, extraits, synth):
    att = json.loads((synth / 'attendus.json').read_text())
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_alti')
    q = lambda sql: socle.psql(base_url, 'essai_alti', sql)  # noqa: E731
    alti = racine_alti(racine, extraits, synth)
    h = socle.Hub(binaire, base_url, 'essai_alti', racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'MH_ALTI_DIR': str(alti)})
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
        # Bases : Paris (100 m au-dessus de l'ellipsoïde), Lyon, New York, sans position.
        q("INSERT INTO bases (mountpoint, origin, state, last_seen_at) VALUES"
          " ('PARI', 'local', 'active', now()), ('LYON', 'local', 'active', now()),"
          " ('NYC1', 'local', 'active', now()), ('SANS', 'local', 'active', now())")
        for mp, (la, lo, hh) in (('PARI', (48.8566, 2.3522, 100.0)), ('LYON', (45.76, 4.84, 200.0)),
                                 ('NYC1', (40.71, -74.0, 10.0))):
            x, y, z = ecef(la, lo, hh)
            q(f"UPDATE bases SET ref_x = {x!r}, ref_y = {y!r}, ref_z = {z!r}, lat = {la}, lon = {lo}"
              f" WHERE mountpoint = '{mp}'")

        def bases(jeton=lect):
            st, js = requete(h.port, 'GET', '/api/v1/bases-extras', jeton=jeton)
            return st, js, {x['mountpoint']: x for x in (js or {}).get('items', [])}

        def regler(corps, jeton=admin):
            return requete(h.port, 'PUT', A, corps, jeton=jeton)

        print('== 1. éteint par défaut')
        st, js, b = bases()
        verifier(st == 200 and js['geoid_enabled'] is False and len(b) == 4
                 and all(x['orthometric_height_m'] is None and x['orthometric_reason'] == 'eteint'
                         and x['geoid_model'] is None for x in b.values()),
                 'altitude des bases éteinte : nulle, raison « eteint »', json.dumps(js)[:400])
        verifier(abs(b['PARI']['ellipsoidal_height_m'] - 100.0) < 1e-3, 'hauteur ellipsoïdale inchangée (100 m)',
                 json.dumps(b['PARI']))
        st, js = requete(h.port, 'GET', A, jeton=lect)
        reg = (js or {}).get('settings', {})
        verifier(st == 200 and reg.get('geoid_enabled') is False and reg.get('geoid_model') == 'auto'
                 and reg.get('relief_source') == 'auto' and reg.get('rover_geoid') == 'relief'
                 and js['origin'] == 'defaut' and js['kept_days'] == 0 and js['root'] is None
                 and js['root_configured'] is True and js['setting_unreadable'] is False
                 and all(m['present'] == (m['id'] in ('raf20', 'egm2008')) for m in js['geoid_models'] if m['id'] != 'custom'),
                 'lecteur : défauts (éteint, auto), sans chemin ; RAF20 et EGM2008 présents', json.dumps(js)[:600])
        src = {x['id']: x for x in js.get('relief_sources', [])}
        verifier(src.get('ign', {}).get('tiles') == 5 and src.get('glo30', {}).get('tiles') == 4
                 and src.get('glo90', {}).get('tiles') is None and src['ign']['dir'] is None
                 and js.get('ign_tiles_ignored') == 1, 'sources : 5 dalles IGN (1 ignorée), 4 GLO-30, pas de GLO-90',
                 json.dumps(js.get('relief_sources')))
        st, js = requete(h.port, 'GET', A, jeton=admin)
        verifier(st == 200 and js['root'] == str(alti) and js['geoid_dir'] == str(alti / 'geoide'),
                 'administrateur : chemins', json.dumps(js)[:300])

        print('== 2. droits et refus')
        st, _ = requete(h.port, 'GET', A)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = regler({'geoid_enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        for corps, quoi in (({'inconnu': 1}, 'clé inconnue'), ({'geoid_model': 'RAF20'}, 'modèle inconnu'),
                            ({'dirs': {'geoid': '../..'}}, 'dossier hors de la racine'),
                            ({'dirs': {'geoid': '/etc'}}, 'dossier absolu'),
                            ({'geoid_model': 'custom'}, 'grille de l\'administrateur sans nom'),
                            ({'geoid_custom_file': '../x.tif'}, 'nom de grille avec chemin'),
                            ({'geoid_enabled': 1}, 'mauvais type'), ([], 'pas un objet')):
            st, js = regler(corps)
            verifier(st == 400, f'{quoi} : refusé (400)', f'{st} {json.dumps(js)}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'altimetrie'") == '0'
                 and q("SELECT count(*) FROM moderation_log WHERE action = 'altimetrie_reglage'") == '0',
                 'aucun réglage écrit ni journalisé par les refus')

        print('== 3. altitude des bases')
        st, js = regler({'geoid_enabled': True})
        verifier(st == 200 and js['settings']['geoid_enabled'] is True and js['origin'] == 'reglage', 'allumé',
                 json.dumps(js)[:300])
        regler({'geoid_enabled': True})
        lg = q("SELECT count(*) FROM moderation_log WHERE action = 'altimetrie_reglage'")
        det = q("SELECT details::text FROM moderation_log WHERE action = 'altimetrie_reglage'")
        verifier(lg == '1' and '"before"' in det and '"after"' in det, 'changement journalisé une fois, avant et après',
                 f'{lg} {det}')
        st, js, b = bases()
        p = b.get('PARI', {})
        verifier(js['geoid_enabled'] is True and p.get('geoid_model') == 'raf20'
                 and abs(p.get('orthometric_height_m', 0) - round(100.0 - N_RAF20_PARIS, 3)) < 0.0015
                 and p.get('orthometric_reason') is None,
                 f'Paris, automatique : RAF20, {100 - N_RAF20_PARIS:.3f} m (PROJ cct)', json.dumps(p))
        for mp, quoi in (('LYON', 'Lyon'), ('NYC1', 'New York')):
            x = b.get(mp, {})
            verifier(x.get('orthometric_height_m') is None and x.get('orthometric_reason') == 'hors_grille'
                     and x.get('geoid_model') == 'egm2008',
                     f'{quoi} hors des extraits : nul, « hors_grille », dernier essayé EGM2008', json.dumps(x))
        x = b.get('SANS', {})
        verifier(x.get('orthometric_height_m') is None and x.get('orthometric_reason') == 'position',
                 'base sans position : raison « position »', json.dumps(x))
        regler({'geoid_model': 'egm2008'})
        st, js, b = bases()
        p = b.get('PARI', {})
        verifier(p.get('geoid_model') == 'egm2008'
                 and abs(p.get('orthometric_height_m', 0) - round(100.0 - N_EGM08_PARIS, 3)) < 0.0015,
                 f'EGM2008 imposé : {100 - N_EGM08_PARIS:.3f} m (PROJ cct)', json.dumps(p))
        regler({'geoid_model': 'egm96'})
        st, js, b = bases()
        p = b.get('PARI', {})
        verifier(p.get('orthometric_height_m') is None and p.get('orthometric_reason') == 'grille_absente'
                 and p.get('geoid_model') == 'egm96', 'EGM96 absent : nul, « grille_absente »', json.dumps(p))
        st, js = regler({'geoid_model': 'custom', 'geoid_custom_file': 'ma-grille.gtx'})
        st, js, b = bases()
        p = b.get('PARI', {})
        verifier(p.get('geoid_model') == 'custom'
                 and abs(p.get('orthometric_height_m', 0) - round(100.0 - N_RAF20_PARIS, 3)) < 0.0015,
                 'grille de l\'administrateur (RAF20 en GTX) : même valeur', json.dumps(p))
        regler({'geoid_custom_file': 'absente.tif'})
        st, js, b = bases()
        verifier(b['PARI'].get('orthometric_reason') == 'grille_absente', 'grille de l\'administrateur absente : raison',
                 json.dumps(b['PARI']))
        regler({'geoid_model': 'auto', 'geoid_custom_file': None})
        st, js, b = bases(jeton=lect)
        verifier(b['PARI'].get('geoid_model') == 'raf20', 'retour en automatique')
        # Filtres de hauteur ellipsoïdale inchangés.
        st, js, b = bases()
        st2, js2 = requete(h.port, 'GET', '/api/v1/bases-extras?alt_min=50&alt_max=150', jeton=lect)
        verifier(st2 == 200 and [x['mountpoint'] for x in js2['items']] == ['PARI'], 'filtre alt_min/alt_max inchangé',
                 json.dumps(js2)[:300])

        print('== 4. hauteur des rovers')
        i5 = att['ign5'][0]   # [lat, lon, z, x, y]
        i25 = att['ign25'][0]
        g = [x for x in att['glo30'] if x[0] == 2.5 and x[1] == 49.5][0]  # [lon, lat, h]
        q("INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at, lat, lon)"
          " VALUES"
          f" (9301, 'client', 'PARI', '203.0.113.31', 'NTRIP EssaiRover/1', now() - interval '1 hour', now(), {i5[0]!r}, {i5[1]!r}),"
          f" (9302, 'client', 'LYON', '203.0.113.32', 'NTRIP EssaiRover/1', now() - interval '2 hours', now(), {i25[0]!r}, {i25[1]!r}),"
          f" (9303, 'client', 'PARI', '203.0.113.33', 'NTRIP EssaiRover/1', now() - interval '3 hours', now(), {g[1]!r}, {g[0]!r}),"
          " (9304, 'client', 'ATLAS', '203.0.113.34', 'NTRIP EssaiRover/1', now() - interval '4 hours', now(), 31.0596, -7.9156)")
        ids = dict(l.split('|') for l in q("SELECT caster_id || '|' || id FROM sessions").splitlines())
        s = {k: ids[str(9300 + k)] for k in range(1, 5)}
        q(f"INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_alt, speed_ms) VALUES"
          f" ({s[1]}, 'statique', 'statique', 4, {i5[2] + 1.8!r}, 0.0),"
          f" ({s[2]}, 'pieton', 'pieton', 4, {i25[2] + 1.5!r}, 1.0),"
          f" ({s[3]}, 'drone', 'drone', 4, {g[2] + 120.0!r}, 5.0),"
          f" ({s[4]}, 'statique', 'statique', 4, 4160.0, 0.0)")
        requete(h.port, 'PUT', R + '/motion/settings', {'enabled': True}, jeton=admin)
        requete(h.port, 'PUT', R + '/agl/settings', {'enabled': True}, jeton=admin)

        def rovers():
            st, js = requete(h.port, 'GET', R + '/motion', jeton=lect)
            return st, js, {str(x['session_id']): x for x in (js or {}).get('rovers', [])}

        st, js, rv = rovers()
        a1, a2, a3, a4 = (rv.get(s[k], {}) for k in range(1, 5))
        verifier(st == 200 and js['agl_enabled'] is True and a1.get('agl_source') == 'ign'
                 and a1.get('agl_ground_datum') == 'NGF-IGN69' and abs(a1.get('agl_m', 0) - 1.8) < 0.051
                 and abs(a1.get('agl_ground_m', 0) - i5[2]) < 0.051 and a1.get('agl_note') == 'separation_absente'
                 and a1.get('agl_basis') == 'altitude_meme_geoide' and a1.get('agl_ground_geoid_m') is None,
                 'IGN 5 m (synthétique) : 1,8 m au-dessus du sol, NGF-IGN69, séparation absente notée', json.dumps(a1))
        verifier(a2.get('agl_source') == 'ign' and abs(a2.get('agl_m', 0) - 1.5) < 0.051, 'IGN 25 m (synthétique) : 1,5 m',
                 json.dumps(a2))
        verifier(a3.get('agl_source') == 'glo30' and a3.get('agl_ground_datum') == 'EGM2008'
                 and abs(a3.get('agl_m', 0) - 120.0) < 0.051 and abs(a3.get('agl_ground_m', 0) - g[2]) < 0.051,
                 'GLO-30 hors des dalles IGN (synthétique) : 120 m, EGM2008', json.dumps(a3))
        verifier(a4.get('agl_m') is None and a4.get('agl_reason') == 'tuile_absente' and a4.get('agl_source') is None,
                 'Toubkal sans dalle : « tuile_absente »', json.dumps(a4))
        regler({'relief_source': 'glo30'})
        st, js, rv = rovers()
        a1 = rv.get(s[1], {})
        verifier(a1.get('agl_reason') == 'tuile_absente' and a1.get('agl_m') is None,
                 'relief imposé GLO-30 : le point IGN (Paris, aucune dalle GLO) est sans valeur', json.dumps(a1))
        regler({'relief_source': 'auto', 'rover_geoid': 'ellipsoide'})
        st, js, rv = rovers()
        a1, a3 = rv.get(s[1], {}), rv.get(s[3], {})
        n1 = gtx_bilineaire(extraits / 'fr_ign_RAF20_paris.gtx', i5[0], i5[1])
        verifier(a1.get('agl_basis') == 'altitude_ellipsoidale' and abs(a1.get('agl_ground_geoid_m', 0) - n1) < 0.0015
                 and abs(a1.get('agl_m', 0) - (i5[2] + 1.8 - (i5[2] + n1))) < 0.051,
                 f'récepteur « ellipsoïde », IGN : ondulation RAF20 {n1:.3f} m retirée', json.dumps(a1))
        verifier(a3.get('agl_m') is None and a3.get('agl_reason') == 'geoide_hors_grille'
                 and a3.get('agl_missing_grid') == 'egm2008',
                 'récepteur « ellipsoïde », GLO-30 hors de l\'extrait d\'EGM2008 : grille nommée', json.dumps(a3))
        regler({'rover_geoid': 'egm96'})
        st, js, rv = rovers()
        a1 = rv.get(s[1], {})
        verifier(a1.get('agl_m') is None and a1.get('agl_reason') == 'geoide_grille_absente'
                 and a1.get('agl_missing_grid') == 'egm96', 'récepteur EGM96 sans la grille : raison et grille nommée',
                 json.dumps(a1))
        regler({'rover_geoid': 'relief'})

        print('== 5. crédits et valeur illisible')
        st, js = requete(h.port, 'GET', A, jeton=lect)
        cr = ' | '.join(js.get('credits', []))
        verifier('RAF20' in cr and 'Etalab' in cr and 'Copernicus' in cr and 'IGN' in cr,
                 'crédits des modèles actifs (RAF20, IGN, Copernicus)', cr)
        avant = q("SELECT count(*) FROM moderation_log WHERE action = 'altimetrie_reglage'")
        q("UPDATE settings SET value = '{\"geoid_enabled\": 1}' WHERE key = 'altimetrie'")
        st, js = requete(h.port, 'GET', A, jeton=admin)
        verifier(st == 200 and js['setting_unreadable'] is True and js['settings']['geoid_enabled'] is False,
                 'valeur illisible : défauts, signalé', json.dumps(js)[:300])
        st, js, b = bases()
        verifier(js['geoid_enabled'] is False and b['PARI']['orthometric_reason'] == 'eteint',
                 'valeur illisible : altitude des bases éteinte')
        verifier(int(avant) >= 8, 'chaque changement journalisé', avant)
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()

    print('== 6. sans MH_ALTI_DIR')
    q("UPDATE settings SET value = '{\"geoid_enabled\": true}' WHERE key = 'altimetrie'")
    h2 = socle.Hub(binaire, base_url, 'essai_alti', racine / 'hub2', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h2.attendre(), 'le hub démarre sans MH_ALTI_DIR')
        st, js = requete(h2.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        st, js, b = (lambda r: (r[0], r[1], {x['mountpoint']: x for x in (r[1] or {}).get('items', [])}))(
            requete(h2.port, 'GET', '/api/v1/bases-extras', jeton=admin))
        verifier(b.get('PARI', {}).get('orthometric_reason') == 'dossier_absent', 'base : « dossier_absent »',
                 json.dumps(b.get('PARI')))
        st, js = requete(h2.port, 'GET', R + '/motion', jeton=admin)
        rv = {str(x['session_id']): x for x in (js or {}).get('rovers', [])}
        verifier(rv.get(s[1], {}).get('agl_reason') == 'dossier_absent', 'rover : « dossier_absent »',
                 json.dumps(rv.get(s[1])))
        st, js = requete(h2.port, 'GET', A, jeton=admin)
        verifier(st == 200 and js['root_configured'] is False and js['root'] is None, 'réglages : pas de racine')
    finally:
        rc = h2.arreter()
    verifier(rc == 0, 'arrêt propre (sans racine)', f'code {rc}')
    texte += h2.texte()
    h3 = socle.Hub(binaire, base_url, 'essai_alti', racine / 'hub3', {'ADMIN_PASSWORD': ADMIN, 'MH_ALTI_DIR': 'alti'})
    try:
        verifier(h3.attendre(delai=30) is False and 'MH_ALTI_DIR : chemin absolu' in h3.texte(),
                 'MH_ALTI_DIR relatif : démarrage refusé, raison écrite')
    finally:
        h3.arreter()

    print('== 7. journal')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('altimétrie : réglage changé dans le back-office' in texte, 'journal : changement noté')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--extraits', required=True, help='tests/donnees/altimetrie')
    ap.add_argument('--synth', required=True, help='grilles de tools/alti_grilles.py synthetiques')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-altimetrie-'))
    try:
        jouer(Path(args.c).resolve(), base_url, racine, Path(args.extraits).resolve(), Path(args.synth).resolve())
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_altimetrie : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
