#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Trajet des corrections sur une base jetable."""
import argparse
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_donnees_simultanes import attendre_lignes, faux_caster  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402


def verifier(ok, titre):
    print(('ok    ' if ok else 'ÉCHEC ') + titre)
    if not ok:
        raise AssertionError(titre)


def bornes(base, db):
    """Exécuter les requêtes de la route dans une transaction où now() reste fixe."""
    source = (Path(__file__).resolve().parents[1] / 'src/routes_corrections.c').read_text(encoding='utf-8')

    def requete_c(nom):
        bloc = source.split('#define ' + nom + ' ', 1)[1].split('\n\n', 1)[0]
        return ''.join(json.loads(ligne.strip().removesuffix('\\').strip())
                       for ligne in bloc.splitlines()[1:])

    sql = ['BEGIN', 'PREPARE clients(text,jsonb,boolean) AS ' + requete_c('CORR_CLIENTS'),
           'PREPARE sorties AS ' + requete_c('CORR_OUTPUTS')]
    for age in (59, 60, 61):
        sql.extend([f"UPDATE rover_derniere_position SET at=now()-interval '{age} seconds'",
                    "EXECUTE clients('VBS','[]',false)"])
    sql.append("""INSERT INTO transform_rules(name,source_mount,target_mount,rules,target_password,status,status_at)
                   SELECT 'regle'||i,'ORIGINE','TEST'||i,'[]','','actif',now()
                   FROM generate_series(1,4) i""")
    # Relevé du trafic en marche : sans lui, l'état d'une transformation est « ancien », quel que soit son âge.
    sql.append("INSERT INTO traffic(minute,mountpoint,rx_bytes) VALUES (date_trunc('minute',now()),'AUTRE',1)")
    for age in (179, 180, 181):
        sql.extend([f"UPDATE transform_rules SET status_at=now()-interval '{age} seconds' WHERE target_mount='TEST1'",
                    'EXECUTE sorties'])
    # Deux minutes couvertes encadrent une minute sans aucun relevé.
    sql.extend(["UPDATE transform_rules SET status_at=now()", 'DELETE FROM traffic', 'DELETE FROM traffic_minutes',
                """INSERT INTO sessions (caster_id,kind,mountpoint,started_at,last_seen_at)
                   VALUES (9210,'source','TEST1',now()-interval '10 minutes',now())""",
                """INSERT INTO traffic(minute,mountpoint,rx_bytes)
                   SELECT date_trunc('minute',now())-m*interval '1 minute','TEST'||i,
                          CASE WHEN i=1 AND m<5 THEN 0 ELSE 500 END
                   FROM generate_series(1,4) i CROSS JOIN (VALUES (5),(3),(1)) minutes(m)""",
                'EXECUTE sorties',
                "UPDATE transform_rules SET enabled=false WHERE target_mount <> 'TEST1'",
                'EXECUTE sorties', 'ROLLBACK'])
    valeurs = [json.loads(ligne) for ligne in socle.psql(base, db, ';\n'.join(sql)).splitlines()]
    verifier(len(valeurs) == 8, 'les huit relevés partagent la même horloge SQL')
    for age, valeur in zip((59, 60, 61), valeurs[:3], strict=True):
        groupe = valeur['groups']['vbs']
        verifier((groupe['fixed'], groupe['unknown']) == ((1, 0) if age <= 60 else (0, 1)),
                 f'position du rover à {age} s')
    for age, valeur in zip((179, 180, 181), valeurs[3:6], strict=True):
        verifier(valeur['tr'] == ({'ok': 4} if age <= 180 else {'ok': 3, 'tr_stale': 1}),
                 f'état des transformations à {age} s')
    verifier(valeurs[6]['tr'] == {'ok': 3, 'tr_no_output': 1}, 'trois sorties sur quatre, sans rover')
    verifier(valeurs[6]['cuts']['tr'] == {'covered_s': 4 * 180, 'count': 1, 'seconds': 120},
             'les quatre transformations cumulent leurs minutes effectivement relevées')
    verifier(valeurs[7]['tr'] == {'tr_no_output': 1}, 'la règle isolée reste sans sortie')
    verifier(valeurs[7]['cuts']['tr'] == {'covered_s': 180, 'count': 1, 'seconds': 120},
             'les minutes non relevées ne comptent ni comme service ni comme coupure')


def exercice(binaire, racine, mode):
    base = os.environ['MH_PUB_DB_URL']
    db = 'trajet_' + mode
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

    def connexion(nom):
        return appel('POST', 'auth/login', 200, {'username': nom, 'password': mdp})['token']

    try:
        verifier(h.attendre(), 'démarrage du Hub')
        admin = connexion('admin')
        appel('GET', 'corrections', 401)
        for nom, role in [('essai-op', 'operator'), ('essai-lecture', 'viewer'), ('essai-base', 'owner')]:
            appel('POST', 'users', 200, {'username': nom, 'password': mdp, 'role': role}, admin)
        appel('GET', 'corrections', 403, jeton=connexion('essai-base'))
        op, lecteur = connexion('essai-op'), connexion('essai-lecture')
        for token in (admin, op, lecteur):
            resultat = appel('GET', 'corrections', 200, jeton=token)
            verifier(resultat['schema'] == 'rtkc.corrections/1', 'schéma du trajet')
            verifier(resultat['rovers'] is None, 'sans observation, aucune estimation')
        verifier('vbsp' not in str(resultat), 'aucune mention de VBS+ pour le lecteur')
        socle.psql(base, db,
                   "INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, vbs_active,"
                   " ip, user_agent, started_at, last_seen_at, lat, lon, distance_km)"
                   " VALUES (9202, 'client', 'VBS', 'VIRT1', true, '198.51.100.22', 'essai-rover',"
                   " now() - interval '1 minute', now(), 46.5, 2.5, 4.2);"
                   " INSERT INTO rover_sessions (session_id, software, ttff_s, time_fix_s, time_float_s,"
                   " time_dgnss_s, time_single_s, fix_losses, gga_count, class, last_quality, last_nsats, time_vbs_s)"
                   " SELECT id, 'essai-logiciel', 12.5, 40, 10, 0, 0, 1, 50, 'statique', 4, 17, 38"
                   " FROM sessions WHERE caster_id = 9202")
        socle.psql(base, db, """
          INSERT INTO settings(key,value) VALUES ('caster:virtual',jsonb_build_object('state','absent','at',now()))
            ON CONFLICT(key) DO UPDATE SET value=excluded.value;
          INSERT INTO rover_derniere_position SELECT id,now() FROM sessions WHERE caster_id=9202;
        """)
        bornes(base, db)
        doc = appel('GET', 'corrections', 200, jeton=admin)
        verifier(doc['rovers']['fixed'] == 1 and doc['rovers']['total'] == 1, 'fixe compté une fois')
        for champ in ('essai-rover', '198.51.100.22', 'essai-logiciel', 'session_id', 'user_agent', 'caster_id'):
            verifier(champ not in str(doc), 'absence de donnée individuelle')
        socle.psql(base, db, "UPDATE rover_derniere_position SET at=now()-interval '61 seconds'")
        verifier(appel('GET', 'corrections', 200, jeton=op)['rovers']['fixed'] == 0, 'résultat périmé')
        socle.psql(base, db, "DELETE FROM sessions WHERE caster_id=9202")
        verifier(socle.psql(base, db, 'SELECT count(*) FROM rover_derniere_position') == '0', 'effacement en cascade')
    finally:
        rc = h.arreter()
        verifier(rc == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du Hub')
        verifier(not socle.ECHECS, 'assainisseurs')


def fin_session(binaire, racine, poller):
    """Le dernier relevé doit partir avec la session, même si son historique reste en base."""
    base, db = os.environ['MH_PUB_DB_URL'], 'trajet_0'

    def sql(texte):
        return socle.psql(base, db, texte)

    sql("""INSERT INTO sessions(caster_id,kind,mountpoint,started_at,last_seen_at)
           VALUES(9203,'client','TEST',now()-interval '2 minutes',now());
           INSERT INTO rover_derniere_position SELECT id,now() FROM sessions WHERE caster_id=9203;""")
    etat = """SELECT (s.ended_at IS NOT NULL)::int,(p.session_id IS NOT NULL)::int FROM sessions s
              LEFT JOIN rover_derniere_position p ON p.session_id=s.id WHERE s.caster_id=9203"""
    verifier(sql(etat) == '0|1', 'session ouverte et heure connue avant la collecte')
    fc, port, journal = faux_caster(binaire.parent / 'faux-caster', racine / 'sans-session', {})
    try:
        h = socle.Hub(binaire, base, db, racine / 'collecte',
                      {'ADMIN_PASSWORD': secrets.token_hex(18)+'Az!', 'MH_MODE_DEMO': '0',
                       'CASTER_ADM_PORT': str(port), 'MH_POLLER': str(poller)})
        try:
            verifier(h.attendre(), 'démarrage avec collecte des sessions simulées')
            final = attendre_lignes(sql, etat, lambda v: v.startswith('1|'))
            verifier(final == '1|0', 'session fermée par la collecte et heure retirée ensemble ('+final+')')
        finally:
            rc = h.arreter()
            verifier(rc == 0, 'arrêt de la collecte')
            socle.sans_rapport_assainisseur(h.texte(), 'journal du Hub avec collecte')
            verifier(not socle.ECHECS, 'assainisseurs après collecte')
    finally:
        fc.terminate()
        try:
            fc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fc.kill()
            fc.wait()
            raise
        finally:
            journal.close()


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', type=Path)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as dossier:
        binaire = Path(args.c).resolve()
        exercice(binaire, Path(dossier), '0')
        fin_session(binaire, Path(dossier), args.poller.resolve() if args.poller else binaire.parent / 'mh-poller-san')
