#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""NEAR ne donne une base que si sa position est crédible.

- Position donnée par le propriétaire : à 500 m au plus de la 1005 reçue, sinon refusée. Sans 1005 connue,
  elle est gardée, mais NEAR ne la donne pas tant que rien ne la confirme.
- Base mise en service automatiquement à sa première position : joignable par son nom, hors de NEAR jusqu'à
  une heure de verdict « ok » de la surveillance, appuyé par des positions, ou jusqu'au geste d'un opérateur.

Le hub et mh-poller tournent sur une base jetable, avec le faux caster en boucle locale (make check-position-proprietaire).
"""
import contextlib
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
from liaison_observation import ecef, position as position_recue  # noqa: E402

LAT, LON = 48.58, 7.75
AILLEURS = {'lat': 43.6, 'lon': 1.44}  # à plus de 600 km
METRE = 1 / 111195.0  # degré de latitude
ANTENNE = (48.5849, 7.7549)  # à 650 m de la même position au centième de degré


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
        table = racine / 'hub' / 'caster' / 'sourcetable.dat'
        parcours(sql, appel, prop, jeton, table)
        mise_en_service(sql, appel, prop, jeton, table)
        with poller(binaire, h.env_hubctl, racine) as p:
            confirmations(sql, appel, jeton, table, p)
            controles(sql, appel, table, p)
    finally:
        code = h.arreter()
        faux.terminate()
        faux.wait(timeout=10)
        verifier(code == 0, 'arrêt propre')


@contextlib.contextmanager
def poller(binaire, env, racine):
    journal = racine / 'mh-poller.log'
    with journal.open('wb') as sortie:
        p = subprocess.Popen([str(binaire.parent / 'mh-poller-san')], env=env, cwd=racine, stdout=sortie, stderr=subprocess.STDOUT)
        try:
            yield p
        finally:
            p.terminate()
            code = p.wait(timeout=60)
    texte = journal.read_text(errors='replace')
    verifier(code == 0 and 'Sanitizer' not in texte and 'runtime error' not in texte, 'mh-poller : arrêt propre')


def attendre(condition, delai, quoi, p=None):
    fin = time.monotonic() + delai
    fait = condition()
    while not fait and (p is None or p.poll() is None) and time.monotonic() < fin:
        time.sleep(0.5)
        fait = condition()
    verifier(fait, quoi)


def publiee(table, mp):
    """« no-near » ou rien, en fin de ligne ; None si la base n'est pas dans la table des sources, ou seulement
    en observation : cette ligne neutre porte aussi « no-near »."""
    return next((t.split(';')[18] for t in table.read_text().splitlines()
                 if t.startswith(f'STR;{mp};') and not t.startswith(f'STR;{mp};Observation;')), None)


def lieu(table, mp):
    """Latitude et longitude publiées, que NEAR lit."""
    return next(tuple(map(float, t.split(';')[9:11])) for t in table.read_text().splitlines() if t.startswith(f'STR;{mp};'))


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


def mise_en_service(sql, appel, prop, jeton, table):
    """Accord donné à l'appairage : le hub met la base en service à sa première position, sans autre regard."""
    def inscrite(mp, lat, lon, accord='true'):
        sql(f"""INSERT INTO bases(mountpoint,origin,state,lat,lon,owner_id,source_user,source_password)
                VALUES ('{mp}','local','validation',{lat},{lon},{prop},'essai','factice');
                INSERT INTO base_attente(mountpoint,apres_position) VALUES ('{mp}',{accord})""")

    autos = tuple(f'AUTO{i}' for i in range(1, 9))
    inscrite('AUTO1', LAT, LON)
    inscrite('AUTO2', LAT + 2000 * METRE, LON)
    inscrite('AUTO3', 'NULL', 'NULL')
    appel('PATCH', 'bases/AUTO3', 200, {'lat': LAT, 'lon': LON}, jeton)
    inscrite('AUTO4', LAT, LON)
    appel('PATCH', 'bases/AUTO4', 200, {'near_excluded': True, 'near_reason': 'mât en travaux'})
    # Vraie demande d'appairage : le hub n'en garde qu'une position au centième de degré, ici à 650 m de l'antenne.
    sql("""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,code,peer_ip,lat,lon,expires_at,reveal_before)
           VALUES ('arrondie','pending','essai','essai','essai','essai','123456','127.0.0.1',48.58,7.75,
                   now()+interval '1 hour',now()+interval '1 minute')""")
    appel('POST', 'pairing/arrondie/accept', 200, {'code': '123456', 'mountpoint': 'AUTO5', 'create': True})
    for mp in ('AUTO6', 'AUTO7', 'AUTO8'):
        inscrite(mp, LAT, LON)
    inscrite('MANU', 48.58, 7.75, 'false')
    for mp in (*autos, 'MANU'):
        position_recue(sql, mp, *(ANTENNE if mp in ('AUTO5', 'MANU') else (LAT, LON)))
    appel('POST', 'bases/MANU/state', 200, {'state': 'active'})
    attendre(lambda: sql("SELECT count(*) FROM bases WHERE mountpoint LIKE 'AUTO_' AND state='active'") == str(len(autos)), 60,
             'toutes ces bases passent en service sans autre clic')
    attendre(lambda: None not in {publiee(table, mp) for mp in (*autos, 'MANU')}, 20, 'toutes joignables par leur nom')
    # En service, mais NEAR attend le contrôle de la position.
    verifier([publiee(table, mp) for mp in autos] == ['no-near'] * len(autos), 'mise en service automatique : hors de NEAR')
    # La position donnée avant est remplacée par la 1005, qui vient de servir de référence.
    verifier([lieu(table, mp) for mp in ('AUTO1', 'AUTO2', 'AUTO5')] == [(LAT, LON), (LAT, LON), ANTENNE] and
             lieu(table, 'MANU') == (48.58, 7.75), 'mise en service automatique : publiée à la position reçue')
    etats = {mp: appel('GET', f'bases/{mp}', 200).get('near', {}).get('pending') for mp in (*autos, 'MANU')}
    verifier(etats == {**dict.fromkeys(autos, 'automatic_service'), 'AUTO4': None, 'MANU': None},
             f'position à contrôler ; retrait de l’équipe gardé : {etats}')
    verifier(publiee(table, 'MANU') == '', 'mise en service par un opérateur : servie, comme avant')
    suivi = appel('GET', 'pairing', 200)
    verifier(set(suivi['in_service']) >= {'AUTO1', 'AUTO2', 'AUTO3', 'MANU'} and
             suivi['near_pending'] == [mp for mp in autos if mp != 'AUTO4'], 'page des appairages : la même attente')
    conseil = {b['mountpoint']: b['served_by_near'] for b in appel('GET', 'rover/bases', 200)['bases']}
    verifier(conseil.get('AUTO1') is False and conseil.get('MANU') is True, 'conseil des rovers : pas par NEAR')
    # Le propriétaire ne lève pas ce contrôle, même avec une position proche de la 1005.
    appel('PATCH', 'bases/AUTO1', 403, {'near_excluded': False}, jeton)
    r = appel('PATCH', 'bases/AUTO1', 200, {'lat': LAT + 100 * METRE, 'lon': LON}, jeton)
    verifier(r['near']['pending'] == 'automatic_service', 'une position du propriétaire ne la fait pas entrer')
    # Un opérateur qui la remet lui-même en service, ou qui lui donne sa position, l'a regardée.
    for etat in ('quarantine', 'active', 'quarantine', 'validation'):
        appel('POST', 'bases/AUTO7/state', 200, {'state': etat})
        verifier(appel('GET', 'bases/AUTO7', 200)['near']['pending'] == 'automatic_service', 'elle attend toujours')
    appel('POST', 'bases/AUTO7/state', 200, {'state': 'active'})
    verifier('near' not in appel('GET', 'bases/AUTO7', 200), 'remise en service par un opérateur : elle n’attend plus')
    attendre(lambda: publiee(table, 'AUTO7') == '', 20, 'et NEAR la donne')
    verifier(sql("""SELECT string_agg(action||':'||(actor IS NOT NULL), ',' ORDER BY id) FROM moderation_log WHERE target='AUTO7'
                    AND action LIKE 'base_near%'""") == 'base_near_pending:false,base_near_confirmed:true', 'journal : qui l’a fait')
    verifier('near' not in appel('PATCH', 'bases/AUTO8', 200, {'lat': LAT, 'lon': LON}) and publiee(table, 'AUTO8') == '',
             'position donnée par un opérateur : elle entre dans NEAR')
    # Référence déplacée ensuite à 2 km de la position publiée : l'heure de contrôle ne suffira pas.
    appel('PATCH', 'bases/AUTO2', 200, dict(zip(('ref_x', 'ref_y', 'ref_z'), ecef(LAT + 2000 * METRE, LON))))


def controles(sql, appel, table, p):
    """La surveillance suit la position : AUTO1 et AUTO5 entrent après une heure, AUTO6 après une heure de positions
    aussi ; AUTO2 (publiée à 2 km de sa référence) attend un opérateur. MANU, retirée parce que son antenne a bougé,
    revient par la même règle."""
    sql("DELETE FROM stream_qc")  # une seule trame factice : flux trop pauvre pour un verdict « ok »
    # AUTO6 et MANU : flux régulier, suivi PPP éteint. Verdict « ok » aussi, mais sans aucune position.
    avec, sans = ('AUTO1', 'AUTO2', 'AUTO5'), ('AUTO6', 'MANU')
    for mp in sans:
        sql(f"""INSERT INTO stream_qc(mountpoint,window_s,bytes,frames,crc_errors,epochs,msg_counts,sats,bands,has_1005,has_1033,
                has_1230,has_eph,score,last_by_type) SELECT '{mp}',10,5000,50,0,10,'{{}}','{{"GPS":12}}','{{}}',true,false,false,false,99,'{{}}'""")
    sql("INSERT INTO base_near(mountpoint,moved_at) VALUES ('MANU',now()-interval '3 hours')")

    def positions(*noms):
        for mp in noms:
            sql(f"""INSERT INTO base_ppp (mountpoint,at,de,dn,du,sigma_e,sigma_n,sigma_u,n_sat,fixed)
                    SELECT '{mp}', now()-make_interval(secs => g), 0.003,0.004,0.005,0.005,0.005,0.01,20,true
                      FROM generate_series(1,5) g""")

    def suivies(depuis, noms, nombre='>= 3'):
        sql('UPDATE base_ppp SET at=now()-make_interval(secs => id % 7)')
        return sql(f"""SELECT count(*) FROM base_watch WHERE mountpoint IN ('{"','".join(noms)}') AND verdict='ok'
                       AND (evidence->>'ppp_n')::int {nombre} AND updated_at > '{depuis}'""") == str(len(noms))

    positions(*avec)
    depuis = sql('SELECT now()')
    attendre(lambda: suivies(depuis, avec) and suivies(depuis, sans, '= 0'), 200,
             'verdict « ok », appuyé par des positions ou non', p)
    verifier({publiee(table, mp) for mp in (*avec, *sans)} == {'no-near'}, 'pas avant une heure')
    # Verdict ancien, mais base mise en service à l'instant : ses positions d'avant ne comptent pas.
    # AUTO6 est en service depuis deux heures, toujours sans position, comme MANU.
    sql("""UPDATE base_watch SET since=now()-interval '2 hours' WHERE mountpoint LIKE 'AUTO_' OR mountpoint='MANU';
           UPDATE base_near SET excluded_at=now()-interval '2 hours' WHERE mountpoint='AUTO6'""")
    depuis = sql('SELECT now()')
    attendre(lambda: suivies(depuis, avec) and suivies(depuis, sans, '= 0'), 200, 'passage suivant de la surveillance', p)
    verifier({publiee(table, mp) for mp in (*avec, *sans)} == {'no-near'}, 'l’heure compte depuis la mise en service')
    positions(*sans)  # suivi PPP allumé : trois solutions ne valent pas une heure
    sql(f"UPDATE base_near SET excluded_at=now()-interval '61 minutes' WHERE mountpoint IN {avec}")
    depuis = sql('SELECT now()')
    attendre(lambda: suivies(depuis, (*avec, *sans)) and publiee(table, 'AUTO1') == publiee(table, 'AUTO5') == '', 200,
             'une heure de position stable, déclarée au centième de degré ou non', p)
    verifier([publiee(table, mp) for mp in sans] == ['no-near'] * 2, 'suivi PPP allumé après deux heures : toujours hors de NEAR')
    verifier(sql(f"SELECT count(*) FROM base_watch WHERE mountpoint IN {sans} AND since > now()-interval '10 minutes'") == '2',
             'leur heure commence aux premières positions, antenne jugée déplacée ou non')
    verifier('near' not in appel('GET', 'bases/AUTO1', 200), 'position contrôlée : la base entre seule dans NEAR')
    verifier(sql("SELECT string_agg(action||':'||(actor IS NOT NULL), ',' ORDER BY id) FROM moderation_log WHERE target='AUTO1'"
                 " AND action LIKE 'base_near%'") == 'base_near_pending:false,base_near_confirmed:false', 'journal du hub')
    # MANU : la surveillance s'est arrêtée onze minutes, l'heure recommence.
    sql(f"""UPDATE base_watch SET since=now()-interval '61 minutes',
            updated_at=CASE mountpoint WHEN 'MANU' THEN now()-interval '11 minutes' ELSE updated_at END WHERE mountpoint IN {sans}""")
    depuis = sql('SELECT now()')
    attendre(lambda: suivies(depuis, sans) and publiee(table, 'AUTO6') == '', 200, 'et l’heure passée, elle entre aussi', p)
    verifier(publiee(table, 'MANU') == 'no-near', 'surveillance arrêtée plus de dix minutes : l’heure repart de zéro')
    sql("UPDATE base_watch SET since=now()-interval '61 minutes' WHERE mountpoint='MANU'")
    attendre(lambda: suivies(depuis, sans) and publiee(table, 'MANU') == '', 200, 'antenne de nouveau stable depuis une heure : elle revient', p)
    verifier([appel('GET', f'bases/{mp}', 200)['near']['pending'] for mp in ('AUTO2', 'AUTO3', 'AUTO4')] ==
             ['automatic_service', 'automatic_service', None],
             'publiée à 2 km de sa référence, position jamais contrôlée, retrait de l’équipe : toujours dehors')
    verifier('near' not in appel('PATCH', 'bases/AUTO2', 200, {'near_excluded': False}) and publiee(table, 'AUTO2') == '',
             'un clic d’un opérateur la fait entrer')
    r = appel('POST', 'bases/bulk', 200, {'mountpoints': ['AUTO3'], 'set': {'near_excluded': True}})
    verifier(r['near']['changed'] == ['AUTO3'] and appel('GET', 'bases/AUTO3', 200)['near']['pending'] is None,
             'retrait par l’équipe : n’attend plus de contrôle')


def confirmations(sql, appel, jeton, table, p):
    """La 1005 arrive : mh-poller rend NEUVE à NEAR, pas LOIN ; un opérateur fait entrer LOIN d'un clic."""
    x, y, z = ecef(LAT + 300 * METRE, LON)
    sql(f"""INSERT INTO base_positions(mountpoint,source,x,y,z) VALUES ('NEUVE','rtcm1005',{x},{y},{z});
            UPDATE base_near SET moved_at=now() WHERE mountpoint='TRAVAUX'""")
    attendre(lambda: publiee(table, 'NEUVE') == '', 50, 'mh-poller lit la 1005', p)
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
