#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrats HTTP sur le hub local et une base jetable, avec les seuls appareils simulés du banc."""
import os
import secrets
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
from liaison_observation import position  # noqa: E402
from essai_etat_public import brut  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402


def verifier(ok, libelle):
    if not ok:
        raise AssertionError(libelle)
    print('ok   ', libelle)


def parcours(sql, appel, racine):
    # L'inscription d'une base ordinaire fait réellement écrire les fichiers
    # par mh_caster_sync et mh_caster_render dans le dossier du hub jetable.
    def inscrire(nom, code):
        appel('POST', 'register', code, {'mountpoint': nom, 'lat': 45.5, 'lon': -0.25}, jeton=None)

    sql("""INSERT INTO settings (key,value) VALUES ('bases:inscription_libre','{"enabled": true}')""")
    inscrire('admin', 409)
    verifier(sql("SELECT count(*) FROM bases WHERE mountpoint='admin'") == '0', 'aucune base ajoutée')
    sql("""INSERT INTO bases(mountpoint,origin,state,source_user,source_password) VALUES
           ('admin','local','active','essai','factice'), ('ORIG','local','active','essai','factice'),
           ('FIN','local','archived',NULL,NULL);
           INSERT INTO transform_rules(name,source_mount,target_mount,rules,target_password)
           VALUES ('essai','ORIG','Admin','{}','factice')""")
    inscrire('near4', 409)
    inscrire('fin', 409)
    inscrire('Orig', 409)
    inscrire('NEUVE1', 200)
    dossier = racine / 'caster'
    noms = [l.partition(':')[0] for l in (dossier / 'source.auth').read_text().splitlines()]
    verifier(noms.count('admin') == 1 and sum(n.lower() == 'admin' for n in noms) == 1
             and 'ORIG' in noms, 'une ligne de régie, base et relais homonymes écartés')
    table = (dossier / 'sourcetable.dat').read_text().lower()
    verifier('str;admin;' not in table and 'str;orig;' in table, 'table des sources cohérente')
    appel('POST', 'transforms', 409, {'name': 'ancien', 'source_mount': 'ORIG',
                                    'target_mount': 'FIN', 'rules': {}})
    appel('PATCH', 'transforms/999999', 404, {'enabled': False})

    def modifier(methode, chemin, donnees=None):
        rep = appel(methode, chemin, 200, donnees)
        verifier(rep.get('warning') == 'Modification enregistrée, configuration du caster non appliquée.',
                 f'{methode} : diffusion non appliquée signalée')
        return rep

    relais = modifier('POST', 'transforms', {'name': 'Relais', 'source_mount': 'ORIG',
                                             'target_mount': 'DEST', 'rules': {}, 'enabled': True})
    chemin = f"transforms/{relais['id']}"
    modifier('PATCH', chemin, {'enabled': False})
    verifier(sql("SELECT enabled FROM transform_rules WHERE target_mount='DEST'") == 'f', 'arrêt enregistré')
    # La suppression doit modifier la publication. Le banc relais couvre le cas déjà arrêté.
    modifier('PATCH', chemin, {'enabled': True})
    modifier('DELETE', chemin)
    verifier(sql("SELECT count(*) FROM transform_rules WHERE target_mount='DEST'") == '0', 'relais supprimé')

    sql("""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,code,peer_ip,
           expires_at,reveal_before) VALUES ('demande','pending','essai','essai','essai','essai',
           '123456','127.0.0.1',now()+interval '1 hour',now()+interval '1 minute')""")
    for etat in ('archived', 'quarantine'):
        sql(f"UPDATE bases SET state='{etat}' WHERE mountpoint='FIN'")
        appel('POST', 'pairing/demande/accept', 409, {'code': '123456', 'mountpoint': 'FIN'})
        verifier(sql("SELECT count(*) FROM station_tokens WHERE mountpoint='FIN'") == '0' and
                 sql("SELECT state FROM pairing_requests WHERE id='demande'") == 'pending',
                 f'{etat} : demande en attente, aucun accès émis')

    sql("UPDATE bases SET state='validation' WHERE mountpoint='FIN'")
    def associer():
        rep = appel('POST', 'bases/FIN/station-tokens', 200, {'scopes': ['status:read']})
        return rep['token_id']

    ancien = associer()
    sql("""UPDATE pairing_requests SET state='expired', decided_how='auto', created_base=true,
           mountpoint='FIN', token_id=(SELECT token_id FROM station_tokens WHERE mountpoint='FIN')
           WHERE id='demande'""")
    recent = associer()
    verifier(ancien != recent, 'deux accès distincts')
    appel('POST', 'pairing/demande/cancel', 200, {'reason': 'doublon'})
    verifier(sql("SELECT state FROM bases WHERE mountpoint='FIN'") == 'validation' and
             sql("SELECT token_id FROM station_tokens WHERE mountpoint='FIN' AND revoked_at IS NULL") == recent,
             'seul le premier accès est retiré, la base reste en validation')


def suspension(sql, appel, nouvelle):
    """Suspendue pendant l'observation, puis remise à valider : l'accord donné avant ne vaut plus."""
    nouvelle('ATT5')
    sql("UPDATE base_attente SET apres_position=true WHERE mountpoint='ATT5'")
    for etat in ('quarantine', 'validation'):
        appel('POST', 'bases/ATT5/state', 200, {'state': etat})
    position(sql, 'ATT5')


def observation(sql, appel, port, racine):
    def relais_publie():
        table, acces = ((racine / 'caster' / f).read_text() for f in ('sourcetable.dat', 'source.auth'))
        return 'STR;REL1;' in table, '\nREL1:' in acces

    def nouvelle(mp, code=200):
        appel('POST', 'register', code, {'mountpoint': mp, 'lat': 48.58, 'lon': 7.75}, jeton=None)

    def activer(code):
        appel('POST', 'bases/ATT1/state', code, {'state': 'active'})

    def conseil():
        v = appel('GET', 'rover/bases', 200)
        return {b['mountpoint'] for b in v['bases']}

    sql("INSERT INTO bases(mountpoint,state,origin,lat,lon) VALUES ('AVANT','validation','local',48,7)")
    nouvelle('ATT1')
    bases = conseil()
    verifier('AVANT' in bases and 'ATT1' not in bases, 'seule la nouvelle inscription est retirée du conseil')
    consentements = appel('GET', 'public-status/consent', 200)['bases']
    verifier('ATT1' not in {r['mountpoint'] for r in consentements}, 'pas de publication en attente')
    sql("""INSERT INTO settings (key,value)
           SELECT 'etat_public.accord.'||mountpoint,'{"enabled":true}'::jsonb FROM bases
           WHERE mountpoint IN ('AVANT','ATT1')""")
    appel('PUT', 'public-status/settings', 200, {'enabled': True})
    statut, _, page = brut(port, '/points-de-montage')
    verifier(statut == 200 and 'AVANT' in page and 'ATT1' not in page,
             'accord présent, seule la base historique figure sur la page publique')
    appel('POST', 'transforms', 200, {'name': 'Relais', 'source_mount': 'ATT1', 'target_mount': 'REL1',
                                      'rules': {}, 'enabled': True})
    verifier(relais_publie() == (False, False), 'relais d’une base en observation non publié')
    activer(409)
    position(sql, 'ATT1', age=121)
    activer(409)
    position(sql, 'ATT1', lat=48.64)
    activer(409)
    sql("UPDATE bases SET ref_x=1,ref_y=2,ref_z=3 WHERE mountpoint='ATT1'")
    x, y, z = position(sql, 'ATT1')
    activer(200)
    limite = time.monotonic() + 20
    while time.monotonic() < limite and relais_publie() != (True, True):
        time.sleep(0.3)
    verifier(relais_publie() == (True, True), 'relais publié après la mise en service')
    verifier('ATT1' in conseil() and sql(f"""SELECT abs(ref_x-{x})<0.001 AND abs(ref_y-{y})<0.001
             AND abs(ref_z-{z})<0.001 FROM bases WHERE mountpoint='ATT1'""") == 't',
             'la dernière position devient la référence, la base est conseillée')
    consentements = appel('GET', 'public-status/consent', 200)['bases']
    verifier('ATT1' in {r['mountpoint'] for r in consentements}, 'publication possible en service')
    appel('POST', 'bases/ATT1/state', 200, {'state': 'validation'})
    verifier(sql("SELECT count(*) FROM bases_en_attente WHERE mountpoint='ATT1'") == '0',
             'la validation ordinaire ne rétablit pas une observation terminée')
    nouvelle('ATT2')
    sql("INSERT INTO station_cles(station_pub,pipeline,mountpoint) VALUES ('fictive','1','ATT2')")
    appel('POST', 'bases/ATT2/station-tokens', 200, {'scopes': ['status:read']})
    appel('POST', 'bases/ATT2/state', 200, {'state': 'archived'})
    verifier(sql("""SELECT source_password IS NULL AND api_token_hash IS NULL AND state='archived'
             AND NOT EXISTS (SELECT FROM station_tokens WHERE mountpoint='ATT2' AND revoked_at IS NULL)
             AND EXISTS (SELECT FROM station_cles WHERE mountpoint='ATT2' AND revoked_at IS NOT NULL)
             FROM bases WHERE mountpoint='ATT2'""") == 't', 'refus et retrait des accès')
    suspension(sql, appel, nouvelle)
    nouvelle('ATT3')
    sql("""UPDATE bases SET lat=NULL,lon=NULL WHERE mountpoint='ATT3';
           UPDATE base_attente SET apres_position=true WHERE mountpoint='ATT3'""")
    position(sql, 'ATT3')
    limite = time.monotonic() + 33
    while time.monotonic() < limite and sql("SELECT state FROM bases WHERE mountpoint='ATT3'") == 'validation':
        time.sleep(0.5)
    verifier(sql("""SELECT state='active' AND abs(lat-48.58)<0.00001 AND abs(lon-7.75)<0.00001
             FROM bases WHERE mountpoint='ATT3'""") == 't', 'accord préalable et position reçue après le clic')
    verifier(sql("SELECT state FROM bases WHERE mountpoint='ATT5'") == 'validation',
             'base suspendue puis remise à valider : attend le clic')
    appel('POST', 'bases/ATT5/state', 200, {'state': 'active'})
    verifier(sql("SELECT count(*) FROM base_attente WHERE mountpoint IN ('ATT1','ATT3')") == '0',
             'un accord ne vaut que pour la première mise en service')
    sql("""WITH t AS (INSERT INTO bases(mountpoint,origin,state)
             SELECT 'OBS'||n,'local','validation' FROM generate_series(1,9) n RETURNING mountpoint)
             INSERT INTO base_attente(mountpoint) SELECT mountpoint FROM t""")
    verifier(sql('SELECT count(*) FROM bases_en_attente') == '10', 'dix observations')
    nouvelle('ATT4', 429)
    verifier(sql("SELECT count(*) FROM bases WHERE mountpoint='ATT4'") == '0', 'aucune onzième base')


def jouer(racine):
    url = os.environ['MH_PUB_DB_URL']
    db = 'essai_noms_montages_http'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')

    def sql(texte):
        return socle.psql(url, db, texte)

    secret = secrets.token_hex(18)
    h = socle.Hub(Path(sys.argv[1]).resolve(), url, db, racine, {'ADMIN_PASSWORD': secret})
    try:
        verifier(h.attendre(), 'démarrage')
        s, reponse = login(h.port, 'admin', secret, '127.0.0.1')
        verifier(s == 200, 'administration')
        admin = reponse['token']

        def appel(methode, chemin, statut, corps=None, jeton=admin, entetes=None):
            code, rep = requete(h.port, methode, '/api/v1/' + chemin, corps, jeton=jeton, entetes=entetes)
            verifier(code == statut, f'{methode} {chemin} : {code}, attendu {statut}')
            return rep

        parcours(sql, appel, racine)
        observation(sql, appel, h.port, racine)
    finally:
        code = h.arreter()
        verifier(code == 0, 'arrêt propre')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='noms_montages_http-') as dossier:
        jouer(Path(dossier))
