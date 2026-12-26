#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Neuf opérations VBS du Hub C, avec et sans activation explicite, sur bases jetables."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time
from threading import Barrier

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402


def verifier(ok, titre):
    print(('ok    ' if ok else 'ÉCHEC ') + titre)
    if not ok:
        raise AssertionError(titre)


def surveiller(h, sql, appel, admin, op, lecteur):
    env = dict(h.env_hubctl, VBSD_BIN='/bin/false')
    # La grille est vide. Un échec de la purge doit conserver la carte et
    # être visible par le personnel, même depuis un autre processus.
    sql("""CREATE FUNCTION echec_carte() RETURNS trigger LANGUAGE plpgsql AS $$
           BEGIN RAISE EXCEPTION 'essai local'; END $$;
           CREATE TRIGGER echec_carte BEFORE DELETE ON vbs_coverage
           FOR EACH STATEMENT EXECUTE FUNCTION echec_carte()""")
    subprocess.run([args.boucle, 'reprise'], env=env, check=True, timeout=30)
    for personne in (op, admin):
        cause = appel('GET', 'vbs', 200, jeton=personne)['coverage_error']
        verifier(cause['reason'] == 'storage' and
                 datetime.fromisoformat(cause['at']).tzinfo is not None, 'cause et date de la panne')
    verifier('coverage_error' not in appel('GET', 'vbs', 200, jeton=lecteur), 'lecture sans détail de panne')
    sql('DROP TRIGGER echec_carte ON vbs_coverage')
    subprocess.run([args.boucle, 'succes'], env=env, check=True, timeout=30)
    verifier('coverage_error' not in appel('GET', 'vbs', 200, jeton=op), 'reprise du calcul')
    verifier(sql("SELECT count(*) FROM settings WHERE key='vbs:coverage_error'") == '0', 'état effacé')

    sql("""INSERT INTO bases(mountpoint,origin,state,owner_id)
           SELECT 'ARCH','local','archived',id FROM users WHERE username='admin';
           INSERT INTO settings(key,value,updated_at) VALUES('meteo:accord:ARCH','{"enabled":true}',now())""")
    route = 'bases/ARCH/meteo/accord'
    appel('PUT', route, 200, {'enabled': False}, admin)
    appel('PUT', route, 404, {'enabled': True}, admin)
    verifier(sql("SELECT count(*) FROM settings WHERE key='meteo:accord:ARCH'") == '0',
             'retrait possible, nouvel accord refusé')
    sql("DELETE FROM bases WHERE mountpoint='ARCH'")

    # Démarrage à froid sans aucune tâche, le moteur reste éteint.
    sonde = appel('POST', 'vbs/probes', 200, {'name': 'repos', 'lat': 46.5, 'lon': 2.5}, op)['id']
    sql(f"UPDATE vbs_probes SET vbs_active=true WHERE id={sonde}")
    etat = f"SELECT vbs_active IS NULL AND served_kind IS NULL FROM vbs_probes WHERE id={sonde}"
    verifier(sql(etat) == 'f', 'ancienne mesure présente')
    qc = subprocess.Popen([args.qc], env=env)
    try:
        fin = time.monotonic() + 30
        while qc.poll() is None and time.monotonic() < fin and sql(etat) != 't':
            time.sleep(0.1)
        verifier(sql(etat) == 't', 'contrôle qualité démarré VBS éteint, dernière mesure effacée')
    finally:
        qc.terminate()
        verifier(qc.wait(timeout=30) == 0, 'arrêt propre du contrôle qualité')
    appel('DELETE', f'vbs/probes/{sonde}', 200, jeton=op)


def exercice(binaire, racine, mode):
    base = os.environ['MH_PUB_DB_URL']
    db = 'vbs_admin_' + mode
    socle.psql(base, 'postgres', 'CREATE DATABASE ' + db)
    mdp = secrets.token_hex(18) + 'Az!'
    env = {'ADMIN_PASSWORD': mdp, 'MH_MODE_DEMO': '0'}
    if mode != 'absent':
        env['VBS_ADMIN'] = mode
    h = socle.Hub(binaire, base, db, racine / db, env)

    def appel(verbe, cle, code, objet=None, jeton=None):
        st, js = requete(h.port, verbe, '/api/v1/' + cle, objet, jeton=jeton)
        verifier(st == code, f'{mode} · {verbe} {cle} → {st} (attendu {code})')
        return js

    def navigateur():
        script = Path(__file__).resolve().parents[3] / 'scripts/test-hub-vbs-administration.cjs'
        subprocess.run(['node', str(script), f'http://127.0.0.1:{h.port}', '0' if mode == '0' else '1'],
                       env=dict(os.environ, ESSAI_VBS_MDP=mdp), check=True)

    def connexion(nom):
        return appel('POST', 'auth/login', 200, {'username': nom, 'password': mdp})['token']

    doc = {'sources': {
        'REF1': {'x_m': 6378137, 'y_m': 0, 'z_m': 0, 'reference_frame': 'ETRF2000', 'calculation_quality': 'FINAL'},
        'REF2': {'x_m': 0, 'y_m': 0, 'z_m': 0}}}
    sonde = {'name': 'controle', 'lat': 46.5, 'lon': 2.5, 'alt': 90}
    operations = [('GET', 'bases', None), ('GET', 'coordinates', None), ('PUT', 'coordinates', doc),
                  ('DELETE', 'coordinates/REF1', None), ('POST', 'reload', None), ('POST', 'probes', sonde),
                  ('PATCH', 'probes/1', {'enabled': False}), ('DELETE', 'probes/1', None), ('GET', 'rovers', None)]
    try:
        verifier(h.attendre(), 'démarrage du Hub')
        admin = connexion('admin')
        etat = appel('GET', 'vbs/settings', 200, jeton=admin)
        verifier(etat.get('administration') is (mode != '0'), 'capacité annoncée')
        verifier(etat['enabled'] is False, 'le moteur reste éteint')
        appel('GET', 'vbs/probes', 200, jeton=admin)
        if mode == '0':
            for methode, chemin, donnees in operations:
                appel(methode, 'vbs/' + chemin, 404, donnees, admin)
            verifier(socle.psql(base, db, 'SELECT (SELECT count(*) FROM vbs_probes) + '
                                          '(SELECT count(*) FROM vbs_coordinates)') == '0', 'aucune écriture')
            navigateur()
            return
        for nom, role in [('essai-op', 'operator'), ('essai-lecture', 'viewer')]:
            appel('POST', 'users', 200, {'username': nom, 'password': mdp, 'role': role}, admin)
        op, lecteur = connexion('essai-op'), connexion('essai-lecture')
        appel('POST', 'vbs/probes', 400, dict(sonde, alt=1e300), op)
        if mode == '1':
            surveiller(h, lambda texte: socle.psql(base, db, texte), appel, admin, op, lecteur)
        for methode, chemin, donnees in operations:
            appel(methode, 'vbs/' + chemin, 401, donnees)
            if methode != 'GET':
                appel(methode, 'vbs/' + chemin, 403, donnees, lecteur)
        verifier(appel('GET', 'vbs/bases', 200, jeton=lecteur) == [], '1 · bases éligibles')
        r = appel('PUT', 'vbs/coordinates?name=preuve', 200, doc, op)
        verifier(r['applied'] == 1 and r['unknown_mountpoints'] == ['REF1'] and r['refused'] == ['REF2'],
                 '2 · import partiel et base inconnue')
        refs = appel('GET', 'vbs/coordinates', 200, jeton=lecteur)
        verifier(len(refs) == 1 and refs[0]['mountpoint'] == 'REF1' and refs[0]['document'] == 'preuve'
                 and not any(k in refs[0] for k in ('x_m', 'y_m', 'z_m')), '3 · métadonnées sans coordonnées')
        verifier(appel('DELETE', 'vbs/coordinates/REF1', 200, jeton=op)['deleted'] and
                 not appel('GET', 'vbs/coordinates', 200, jeton=admin), '4 · suppression de la référence')
        resultat = appel('POST', 'vbs/reload', 200, jeton=op)
        verifier(isinstance(resultat['regenerated'], bool), '5 · régénération sans allumer le moteur')
        cible = 'vbs/probes/' + str(appel('POST', 'vbs/probes', 200, sonde, op)['id'])
        sondes = lambda: appel('GET', 'vbs/probes', 200, jeton=lecteur)  # noqa: E731
        verifier(sondes()[0]['name'] == sonde['name'] and sondes()[0]['enabled'], '6 · création d’une sonde')
        for active in (False, True):
            appel('PATCH', cible, 200, {'enabled': active}, op)
            verifier(sondes()[0]['enabled'] is active, '7 · suspension et reprise')
        verifier(appel('DELETE', cible, 200, jeton=op)['deleted'] and not sondes(), '8 · suppression de la sonde')
        verifier(appel('GET', 'vbs/rovers', 200, jeton=lecteur) == [], '9 · sessions VBS')
        verifier(not appel('GET', 'vbs/settings', 200, jeton=admin)['enabled'], 'aucune mise en marche implicite')
        navigateur()

        # Le navigateur a exercé les listes vides. Vérifier aussi les champs réellement
        # transmis par le Hub sur une session avec position, adresse et mesures de FIX.
        socle.psql(base, db,
                   "INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, vbs_active,"
                   " ip, user_agent, started_at, last_seen_at, lat, lon, distance_km)"
                   " VALUES (9202, 'client', 'VBS', 'VIRT1', true, '198.51.100.22', 'essai-rover',"
                   " now() - interval '1 minute', now(), 46.5, 2.5, 4.2);"
                   " INSERT INTO rover_sessions (session_id, software, ttff_s, time_fix_s, time_float_s,"
                   " time_dgnss_s, time_single_s, fix_losses, gga_count, class, last_quality, last_nsats, time_vbs_s)"
                   " SELECT id, 'essai-logiciel', 12.5, 40, 10, 0, 0, 1, 50, 'statique', 4, 17, 38"
                   " FROM sessions WHERE caster_id = 9202")
        session, debut = socle.psql(base, db, "SELECT id, started_at FROM sessions WHERE caster_id = 9202").split('|')
        public, = appel('GET', 'vbs/rovers', 200, jeton=lecteur)
        verifier(set(public) == {'session_id', 'vbs_active', 'virtual_mountpoint', 'duration_s',
                                 'ttff_s', 'fix_losses', 'fix_pct'} and public['vbs_active'] is True
                 and public['virtual_mountpoint'] == 'VIRT1' and public['duration_s'] >= 60
                 and (public['ttff_s'], public['fix_losses'], public['fix_pct']) == (12.5, 1, 80),
                 'lecteur · seulement les sept indicateurs, sans adresse ni position')
        details = {'caster_id': 9202, 'class': 'statique', 'ip': '198.51.100.22',
                   'user_agent': 'essai-rover', 'software': 'essai-logiciel', 'lat': 46.5, 'lon': 2.5,
                   'distance_km': 4.2, 'nsats': 17, 'quality': 4, 'time_vbs_s': 38}
        for role, jeton in (('opérateur', op), ('administrateur', admin)):
            complet, = appel('GET', 'vbs/rovers', 200, jeton=jeton)
            age = socle.psql(base, db, "SELECT extract(epoch FROM now() - started_at)::bigint"
                                      " FROM sessions WHERE caster_id = 9202")
            verifier(set(complet) == set(public) | set(details) | {'started_at'}
                     and complet['session_id'] == public['session_id'] == int(session)
                     and complet['vbs_active'] is True
                     and all(complet[k] == v for k, v in public.items() if k != 'duration_s')
                     and type(complet['duration_s']) is int
                     and public['duration_s'] <= complet['duration_s'] <= int(age)
                     and datetime.fromisoformat(complet['started_at']) == datetime.fromisoformat(debut)
                     and all(complet[k] == v for k, v in details.items()),
                     f'{role} · les 19 champs de la session semée sont conservés')

        # Une reprise consomme une place au même titre qu'une création.
        ids = [appel('POST', 'vbs/probes', 200, dict(sonde, name=f'essai{i}'), op)['id'] for i in range(8)]
        premiere, deuxieme = ('vbs/probes/' + str(i) for i in ids[:2])
        appel('PATCH', premiere, 200, {'enabled': False}, op)
        appel('POST', 'vbs/probes', 200, dict(sonde, name='remplacement'), op)
        appel('PATCH', premiere, 400, {'enabled': True}, op)
        appel('POST', 'vbs/probes', 400, dict(sonde, name='de_trop'), op)
        appel('PATCH', deuxieme, 200, {'enabled': True}, op)
        appel('PATCH', 'vbs/probes/999999', 404, {'enabled': True}, op)
        verifier([s['id'] for s in sondes() if not s['enabled']] == [ids[0]],
                 'à huit actives, la reprise est refusée et la sonde reste suspendue')
        appel('PATCH', deuxieme, 200, {'enabled': False}, op)
        depart = Barrier(2, timeout=10)

        def concourir(methode, chemin, donnees):
            depart.wait()
            return requete(h.port, methode, '/api/v1/' + chemin, donnees, jeton=op)[0]

        with ThreadPoolExecutor(max_workers=2) as pool:
            reprise = pool.submit(concourir, 'PATCH', premiere, {'enabled': True})
            creation = pool.submit(concourir, 'POST', 'vbs/probes', dict(sonde, name='derniere'))
            verifier(sorted((reprise.result(), creation.result())) == [200, 400]
                     and sum(s['enabled'] for s in sondes()) == 8,
                     'création et reprise concurrentes · une seule obtient la dernière place')
    finally:
        rc = h.arreter()
        verifier(rc == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du Hub')
        verifier(not socle.ECHECS, 'assainisseurs')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--boucle', required=True)
    ap.add_argument('--qc', required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as dossier:
        for cas in ('absent', '0', 'invalide', '1'):
            exercice(Path(args.c).resolve(), Path(dossier), cas)
