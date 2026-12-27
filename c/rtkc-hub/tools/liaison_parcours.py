# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mise à niveau, coupure sans clé, archives et noms de récepteur.

Inclus dans check-liaison. Parcours seul sur le banc jetable :
tools/base_jetable.sh python3 -I tools/essai_liaison.py build/mh-backoffice-san --parcours
"""
import json
import shutil
from pathlib import Path

import banc
import donnees_hub
from essai_migrations_deplacees import migrer
from essai_noms_montages_http import requete, verifier


def avant_liaisons(d, binaire, url, sql):
    avant = d / 'avant'
    avant.mkdir()
    for chemin in donnees_hub.migrations().glob('*.sql'):
        if int(chemin.name.split('_')[0]) < 196:
            shutil.copyfile(chemin, avant / chemin.name)
    resultat, sortie = migrer(binaire.parent / 'mh-hubctl-san', url, avant)
    verifier(resultat == 0, 'mise en place de l’ancien schéma ' + sortie[-120:])
    verifier(sql("SELECT to_regclass('station_cles') IS NULL") == 't', 'aucune table de clés avant la mise à niveau')
    cle = banc.cle_station('Ancienne')[1]
    sql(f"""INSERT INTO bases(mountpoint,origin,state,source_user,source_password) VALUES
            ('SGC','local','active','SGC','factice'), ('SOLO','local','active','SOLO','factice');
            INSERT INTO station_tokens(token_id,mountpoint,secret_hash) VALUES ('ancienjeton1','SGC','factice');
            INSERT INTO pairing_requests(id,state,station_pub,name,commitment,hub_nonce,ca_fp,peer_ip,
                                         mountpoint,token_id,expires_at,reveal_before,decided_at)
            VALUES ('ancienne','done','{cle}','Ancienne','essai','essai','essai','127.0.0.1',
                    'SGC','ancienjeton1',now(),now(),now())""")


def anciens_parcours(d, port, sql, gestion, ouvrir, station):
    def liees(mp=None):
        return gestion('pairing/linked' + (f'?mountpoint={mp}' if mp else ''))['stations']

    def retirer(mp, type_attendu=None):
        lignes = liees(mp)
        verifier(len(lignes) == 1 and lignes[0]['mountpoints'] == [mp] and lignes[0] in liees(),
                 f'{mp} figure dans les deux listes')
        s = lignes[0]
        if type_attendu:
            verifier(s['kind'] == type_attendu, f'{mp} : {type_attendu}')
        route = f'bases/{mp}/unlink-station'
        corps = {'station_id': s['station_id']}
        verifier(gestion(route, corps)['ok'], f'{mp} : retrait accepté')
        gestion(route, corps, 409)
        verifier(not liees(mp) and sql(f"""SELECT source_password IS NULL AND api_token_hash IS NULL
                 AND NOT EXISTS (SELECT FROM station_tokens WHERE mountpoint='{mp}' AND revoked_at IS NULL)
                 FROM bases WHERE mountpoint='{mp}'""") == 't', f'{mp} : tous les accès retirés')
        verifier(not any(l.startswith(mp + ':') for l in (d / 'publication' / 'source.auth').read_text().splitlines()),
                 f'{mp} : publication retirée')

    def demande(nom, mp, pipeline='R1'):
        i, corps = ouvrir(nom, mp, pipes=[pipeline])
        verifier(station(nom, i + '/reveal', corps)['state'] == 'pending', f'{mp} attend un accord humain')
        return i

    def carte(i):
        return next(r for r in gestion()['requests'] if r['id'] == i[1:])

    def accepter(nom, i, mp, creation):
        rep = gestion(f'pairing{i}/accept', {'mountpoints': [mp], 'create': True, 'exact_mountpoints': True})
        verifier(rep['mountpoints'] == [mp] and rep['created_base'] is creation, f'nom annoncé respecté pour {mp}')
        station(nom, i + '/confirm', {})

    def ancien():
        verifier(sql("SELECT count(*) FROM station_cles WHERE mountpoint='SGC'") == '0',
                 'ancien appairage terminé sans ligne station_cles')
        token = gestion('bases/SGC/station-tokens', {'scopes': ['status:read']})['token']
        verifier(requete(port, 'GET', '/api/v1/station/generations', jeton=token)[0] == 200,
                 'accès effectif avant déliaison')
        retirer('SGC', 'legacy')
        verifier(requete(port, 'GET', '/api/v1/station/generations', jeton=token)[0] == 401,
                 'accès retiré malgré l’absence de clé')
        sql("DELETE FROM pairing_requests WHERE id='ancienne'")
        i = demande('Ancienne', 'SGC')
        verifier(carte(i)['existing_bases'][0]['unlinked'], 'clé ancienne mémorisée sans rendre les accès')
        accepter('Ancienne', i, 'SGC', False)
        verifier(requete(port, 'GET', '/api/v1/station/generations', jeton=token)[0] == 401,
                 'le nouvel accord ne rétablit aucun ancien jeton')

    def invitation():
        sql("""INSERT INTO bases(mountpoint,origin,state) VALUES ('INV','local','active'),('MAN','local','active');
               INSERT INTO station_invitation_batches(id,body_sha256) VALUES ('lot','essai');
               INSERT INTO station_invitations(id,batch_id,station_id,mountpoint,secret_sha256,scopes,expires_at)
               VALUES ('i','lot','invite','INV',repeat('0',64),'{status:read}',now()+interval '1 day')""")
        retirer('INV', 'legacy')
        verifier(sql("SELECT state FROM station_invitations WHERE id='i'") == 'revoked', 'invitation retirée')
        gestion('bases/MAN/station-tokens', {'scopes': ['status:read']})
        retirer('MAN', 'legacy')

    def mot_de_passe():
        jeton = gestion('bases/SOLO/station-tokens', {'scopes': ['status:read']})
        ancienne = liees('SOLO')
        gestion('station-tokens/' + jeton['token_id'], methode='DELETE')
        if ancienne:
            gestion('bases/SOLO/unlink-station', {'station_id': ancienne[0]['station_id']}, 409)
        gestion('caster/reload', {})
        verifier(any(l.startswith('SOLO:') for l in (d / 'publication' / 'source.auth').read_text().splitlines()),
                 'la révocation du jeton seul laisse la publication active')
        retirer('SOLO', 'password')

    def archives(mp, retrait):
        accepter(mp, demande(mp, mp), mp, True)
        if retrait:
            retirer(mp)
        gestion(f'bases/{mp}/state', {'state': 'archived'})
        i = demande(mp, mp)
        gestion(f'pairing{i}/accept', {'mountpoints': [mp], 'create': True}, 409)
        b = carte(i)['existing_bases'][0]
        verifier(b['linked'] and b['state'] == 'archived' and not b['available'] and
                 sql(f"SELECT count(*) FROM bases WHERE mountpoint LIKE '{mp}-%'") == '0',
                 f'{mp} : archive reconnue, aucune base suffixée')
        gestion(f'bases/{mp}/state', {'state': 'validation'})
        accepter(mp, i, mp, False)

    def homonyme():
        sql("""INSERT INTO bases(mountpoint,origin,state) VALUES
               ('EST','local','archived'), ('EST-2','local','active')""")
        i = demande('Autre', 'EST')
        verifier(carte(i)['suggested_mountpoints'] == ['EST-3'], 'nom libre annoncé avant accord')
        sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('EST-3','local','active')")
        gestion(f'pairing{i}/accept', {'mountpoints': ['EST-3'], 'create': True, 'exact_mountpoints': True}, 409)
        verifier(carte(i)['suggested_mountpoints'] == ['EST-4'], 'nouveau nom annoncé si le premier est pris')
        accepter('Autre', i, 'EST-4', True)

    def recepteur():
        accepter('Maison', demande('Maison', 'TOIT'), 'TOIT', True)
        retirer('TOIT')
        regles = gestion('pairing/auto')['policy']
        gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')
        try:
            i = demande('Maison', 'toit', 'nouveau')
            b = carte(i)['existing_bases'][0]
            verifier(b['linked'] and b['unlinked'] and b['mountpoint'] == 'TOIT',
                     'nom conservé avec clé identique et récepteur renommé')
            accepter('Maison', i, 'TOIT', False)
            verifier(sql("SELECT pipeline FROM station_cles WHERE mountpoint='TOIT' AND revoked_at IS NULL")
                     == 'nouveau', 'seul le nouveau récepteur est lié')
        finally:
            gestion('pairing/auto', regles, methode='PUT')

    def migration():
        ecarts = json.loads((Path(__file__).resolve().parents[1] / 'banc/ecarts_c.json').read_text())
        critere = "version = 198 AND description = 'station deliee'"
        entrees = [e for e in ecarts['tables']['_sqlx_migrations'] if e['ou'] == critere]
        verifier(len(entrees) == 1 and entrees[0]['requise'] is True and
                 sql('SELECT count(*) FROM _sqlx_migrations WHERE ' + critere) == '1',
                 'une seule migration 0198, déclarée et requise')

    echecs = []
    for test in (ancien, invitation, mot_de_passe, lambda: archives('CAP', True),
                 lambda: archives('LAC', False), homonyme, migration, recepteur):
        try:
            test()
        except (AssertionError, KeyError, IndexError, RuntimeError) as e:
            echecs.append(f'{test.__name__} : {e}')
            sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending')")
    if echecs:
        raise AssertionError('\n'.join(echecs))
