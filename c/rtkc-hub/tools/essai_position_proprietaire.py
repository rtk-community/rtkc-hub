#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Position donnée par le propriétaire d'une base : à 500 m au plus de la 1005 reçue, sinon refusée.

Sans 1005 connue, la position est gardée mais NEAR ne la donne pas tant que rien ne la confirme. Le hub
et mh-poller tournent sur une base jetable, avec le faux caster en boucle locale (make check-position-proprietaire).
"""
import json
import os
import secrets
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
from essai_noms_montages_http import socle, requete, verifier, login  # noqa: E402
from liaison_observation import ecef  # noqa: E402

LAT, LON = 48.58, 7.75
AILLEURS = {'lat': 43.6, 'lon': 1.44}  # à plus de 600 km
METRE = 1 / 111195.0  # degré de latitude


def jouer(racine):
    url, db = os.environ['MH_PUB_DB_URL'], 'essai_position_proprietaire'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')
    binaire = Path(sys.argv[1]).resolve()
    simulation = racine / 'simulation'
    simulation.mkdir()
    for nom, donnees in {'net': {}, 'mem': {'heap': 1}, 'nodes': {}, 'reload.post': {'result': 1},
                         'livesources': {'LOCAL': {'livesources': {}}},
                         'virtual': {'mountpoints': [], 'rovers': [], 'bases': [], 'truncated': False}}.items():
        (simulation / nom).write_text(json.dumps(donnees))
    port, ntrip = socle.port_libre(), socle.port_libre()
    faux = subprocess.Popen([str(binaire.parent / 'faux-caster'), str(port), str(simulation), str(racine / 'journal'), str(ntrip)],
                            env={'MAPI_PASSWORD': 'mapi-factice', 'MAPI_USER': 'admin'}, stdout=subprocess.DEVNULL)
    secret = secrets.token_hex(18)
    h = socle.Hub(binaire, url, db, racine / 'hub', {'ADMIN_PASSWORD': secret, 'CASTER_ADM_PORT': str(port),
                                                     'CASTER_PORT': str(ntrip)})

    def sql(texte):
        return socle.psql(url, db, texte)

    try:
        verifier(h.attendre(), 'démarrage')
        admin = login(h.port, 'admin', secret, '127.0.0.1')[1]['token']

        def appel(methode, chemin, statut, corps=None, jeton=admin):
            code, rep = requete(h.port, methode, '/api/v1/' + chemin, corps, jeton=jeton)
            champs = {k: v for k, v in (corps or {}).items() if k != 'password'}
            verifier(code == statut, f'{methode} {chemin} {json.dumps(champs, ensure_ascii=False)} : {code}, attendu {statut} {rep if code != statut else ""}')
            return rep

        mdp = secrets.token_hex(18)
        prop = appel('POST', 'users', 200, {'username': 'proprio', 'password': mdp, 'role': 'owner'})['id']
        jeton = login(h.port, 'proprio', mdp, '127.0.0.1')[1]['token']
        parcours(sql, appel, prop, jeton, racine / 'hub' / 'caster' / 'sourcetable.dat')
        confirmations(sql, appel, jeton, racine / 'hub' / 'caster' / 'sourcetable.dat', binaire, h.env_hubctl, racine)
    finally:
        code = h.arreter()
        faux.terminate()
        faux.wait(timeout=10)
        verifier(code == 0, 'arrêt propre')


def parcours(sql, appel, prop, jeton, table):
    def recue(mp, lat, lon, quand='now()'):
        x, y, z = ecef(lat, lon)
        sql(f"INSERT INTO base_positions(mountpoint,source,x,y,z,at) VALUES ('{mp}','rtcm1005',{x},{y},{z},{quand})")

    def creer(mp, lat, lon, etat='active'):
        sql(f"""INSERT INTO bases(mountpoint,origin,state,lat,lon,owner_id,source_user,source_password)
                VALUES ('{mp}','local','{etat}',{lat},{lon},{prop},'essai','factice')""")

    def ligne(mp):
        champs = next(t for t in table.read_text().splitlines() if t.startswith(f'STR;{mp};')).split(';')
        return float(champs[9]), float(champs[10]), champs[18]

    def pose(mp, statut, corps):
        return appel('PATCH', f'bases/{mp}', statut, corps, jeton)

    def position(mp):
        return sql(f"SELECT lat,lon FROM bases WHERE mountpoint='{mp}'")

    creer('PROP1', LAT, LON)
    recue('PROP1', LAT, LON, "now()-interval '400 days'")
    # NEAR lit la position de la table des sources : elle doit rester celle de la base.
    r = pose('PROP1', 409, AILLEURS)
    verifier(r['code'] == 'position_far' and 'opérateur' in r['error'] and position('PROP1') == f'{LAT}|{LON}',
             'position à 600 km refusée au propriétaire, avec la raison ; une 1005 ancienne compte toujours')
    pose('PROP1', 409, {'lat': AILLEURS['lat']})
    pose('PROP1', 409, {'lon': AILLEURS['lon']})
    pose('PROP1', 409, {'lat': LON, 'lon': LAT})
    # Une 1005 aberrante (zéros) ne remplace pas la dernière position plausible.
    sql("INSERT INTO base_positions(mountpoint,source,x,y,z) VALUES ('PROP1','rtcm1005',0,0,0)")
    pose('PROP1', 409, {'lat': 0, 'lon': 0})
    pose('PROP1', 409, {'lat': LAT + 520 * METRE, 'identifier': 'Ailleurs'})
    verifier(sql("SELECT identifier FROM bases WHERE mountpoint='PROP1'") == '', 'refus : rien d’autre n’est enregistré')
    pose('PROP1', 200, {'lat': LAT + 480 * METRE})
    verifier(ligne('PROP1') == (round(LAT + 480 * METRE, 4), LON, ''), 'à 480 m : enregistrée, publiée et servie par NEAR')
    pose('PROP1', 409, {'lat': LAT + 960 * METRE})
    pose('PROP1', 200, {'lat': None, 'lon': None, 'country': 'FRA'})
    verifier(position('PROP1').startswith(str(LAT + 480 * METRE)[:9]), 'valeurs vides : position inchangée')
    for corps in ({'lat': 91, 'lon': LON}, {'lat': LAT, 'lon': 181}, {'lat': -90.001, 'lon': LON}):
        verifier(pose('PROP1', 400, corps)['code'] == 'position_invalid', 'hors du globe : refusée')

    # Un opérateur ou un administrateur le peut toujours ; le propriétaire peut renvoyer sa fiche telle quelle.
    appel('PATCH', 'bases/PROP1', 200, AILLEURS)
    verifier(ligne('PROP1')[:2] == (43.6, 1.44) and ligne('PROP1')[2] == '', 'l’équipe garde la main')
    pose('PROP1', 200, {**AILLEURS, 'identifier': 'Toulouse'})
    pose('PROP1', 409, {'lat': 43.7})
    pose('PROP1', 200, {'lat': LAT, 'lon': LON})

    # 180e méridien et pôle : 222 m et 1 km de part et d'autre.
    creer('MERID', 0, 179.999)
    recue('MERID', 0, 179.999)
    pose('MERID', 200, {'lon': -179.999})
    pose('MERID', 409, {'lon': -179.99})
    creer('POLE', 89.999, 0)
    recue('POLE', 89.999, 0)
    pose('POLE', 200, {'lon': 180})
    pose('POLE', 409, {'lat': 89.99})

    # Base neuve, encore sans 1005 : la saisie est gardée, NEAR attend.
    creer('NEUVE', 'NULL', 'NULL')
    verifier(pose('NEUVE', 400, {'lat': LAT})['code'] == 'position_incomplete', 'latitude seule : les deux sont demandées')
    r = pose('NEUVE', 200, AILLEURS)
    verifier(r['near']['excluded'] and r['near']['pending'] == 'owner_position' and r['lat'] == 43.6,
             'sans 1005 connue : gardée, hors de NEAR')
    verifier(ligne('NEUVE') == (43.6, 1.44, 'no-near'), 'toujours joignable par son nom')
    pose('NEUVE', 200, {'lat': LAT, 'lon': LON})
    verifier(ligne('NEUVE')[2] == 'no-near', 'une seconde saisie ne la fait pas entrer')
    pose('NEUVE', 403, {'near_excluded': False})
    # Ici, la 1005 arrive trop loin de la position gardée.
    creer('LOIN', 'NULL', 'NULL')
    pose('LOIN', 200, AILLEURS)
    recue('LOIN', LAT, LON)
    pose('LOIN', 409, {'lat': 43.61})
    pose('LOIN', 200, {'identifier': 'Loin'})
    verifier(ligne('LOIN')[2] == 'no-near', 'une 1005 loin de la position ne la confirme pas')
    creer('EQUIPE', 'NULL', 'NULL')
    pose('EQUIPE', 200, AILLEURS)
    verifier('near' not in appel('PATCH', 'bases/EQUIPE', 200, {'lat': 43.5, 'lon': 1.4}) and ligne('EQUIPE')[2] == '',
             'position donnée par l’équipe : servie')
    # Un retrait de l'équipe garde son motif.
    creer('TRAVAUX', 'NULL', 'NULL')
    appel('PATCH', 'bases/TRAVAUX', 200, {'near_excluded': True, 'near_reason': 'mât en travaux'})
    r = pose('TRAVAUX', 200, AILLEURS)
    verifier(r['near']['reason'] == 'mât en travaux' and r['near']['pending'] is None, 'retrait de l’équipe gardé')
    # Retrait voulu par l'équipe pendant l'attente : la 1005 à 0 m ne la rendra pas (voir confirmations).
    creer('GROUPE', 'NULL', 'NULL')
    pose('GROUPE', 200, {'lat': LAT, 'lon': LON})
    r = appel('POST', 'bases/bulk', 200, {'mountpoints': ['GROUPE'], 'set': {'near_excluded': True}})
    verifier(r['near']['changed'] == ['GROUPE'] and
             appel('GET', 'bases/GROUPE', 200)['near']['pending'] is None, 'retrait de l’équipe : n’attend plus rien')
    recue('GROUPE', LAT, LON)
    # Aucune autre route n'écrit la position au nom d'un propriétaire.
    appel('POST', 'bases', 403, {'mountpoint': 'CREE1', **AILLEURS}, jeton)
    appel('POST', 'bases/bulk', 403, {'mountpoints': ['PROP1'], 'set': {'qc_enabled': True}}, jeton)
    # Base d'avant la mise à jour : position ancienne et sans 1005, rien ne change tant qu'on n'y touche pas.
    creer('AVANT', 45.0, 3.0)
    pose('AVANT', 200, {'identifier': 'Avant'})
    verifier(ligne('AVANT') == (45.0, 3.0, ''), 'base déjà en service : inchangée')


def confirmations(sql, appel, jeton, table, binaire, env, racine):
    """La 1005 arrive : mh-poller rend NEUVE à NEAR, pas LOIN ; un opérateur fait entrer LOIN d'un clic."""
    x, y, z = ecef(LAT + 300 * METRE, LON)
    sql(f"""INSERT INTO base_positions(mountpoint,source,x,y,z) VALUES ('NEUVE','rtcm1005',{x},{y},{z});
            UPDATE base_near SET moved_at=now() WHERE mountpoint='TRAVAUX'""")
    journal = racine / 'mh-poller.log'
    with journal.open('wb') as sortie:
        p = subprocess.Popen([str(binaire.parent / 'mh-poller-san')], env=env, cwd=racine, stdout=sortie, stderr=subprocess.STDOUT)
        try:
            fin = time.monotonic() + 50
            while sql("SELECT count(*) FROM base_near WHERE mountpoint='NEUVE'") != '0' or 'NEUVE;' not in table.read_text() or \
                    'no-near' in next(t for t in table.read_text().splitlines() if t.startswith('STR;NEUVE;')):
                verifier(p.poll() is None and time.monotonic() < fin, 'mh-poller lit la 1005')
                time.sleep(0.5)
        finally:
            p.terminate()
            code = p.wait(timeout=60)
    texte = journal.read_text(errors='replace')
    verifier(code == 0 and 'Sanitizer' not in texte and 'runtime error' not in texte, 'mh-poller : arrêt propre')
    verifier('near' not in appel('GET', 'bases/NEUVE', 200, jeton=jeton), '1005 à 300 m : la base entre seule dans NEAR')
    verifier(appel('GET', 'bases/LOIN', 200, jeton=jeton)['near']['pending'] == 'owner_position' and
             sql("SELECT reason FROM base_near WHERE mountpoint='TRAVAUX'") == 'mât en travaux' and
             sql("SELECT excluded FROM base_near WHERE mountpoint='GROUPE'") == 't', 'les autres restent dehors')
    verifier(sql("""SELECT string_agg(action||':'||(actor IS NOT NULL), ',' ORDER BY id) FROM moderation_log
                    WHERE target='NEUVE' AND action LIKE 'base_near%'""") == 'base_near_pending:true,base_near_confirmed:false',
             'journal : saisie du propriétaire, puis confirmation du hub')
    verifier('near' not in appel('PATCH', 'bases/LOIN', 200, {'near_excluded': False}), 'un clic de l’équipe suffit')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='position_proprietaire-') as dossier:
        jouer(Path(dossier))
