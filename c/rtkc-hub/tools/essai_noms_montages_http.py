#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrats HTTP sur le hub local et une base jetable, avec les seuls appareils simulés du banc."""
import os
import secrets
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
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

    inscrire('admin', 409)
    verifier(sql("SELECT count(*) FROM bases WHERE mountpoint='admin'") == '0', 'aucune base ajoutée')
    sql("""INSERT INTO bases(mountpoint,origin,state,source_user,source_password) VALUES
           ('admin','local','active','essai','factice'), ('ORIG','local','active','essai','factice'),
           ('FIN','local','archived',NULL,NULL);
           INSERT INTO transform_rules(name,source_mount,target_mount,rules,target_password)
           VALUES ('essai','ORIG','Admin','{}','factice')""")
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
    finally:
        code = h.arreter()
        verifier(code == 0, 'arrêt propre')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='noms_montages_http-') as dossier:
        jouer(Path(dossier))
