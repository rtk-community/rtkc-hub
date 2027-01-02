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
            ('EXC','local','active','EXC','factice'), ('SOLO','local','active','SOLO','factice');
            INSERT INTO station_tokens(token_id,mountpoint,secret_hash) VALUES ('ancienjeton1','EXC','factice');
            INSERT INTO pairing_requests(id,state,station_pub,name,commitment,hub_nonce,ca_fp,peer_ip,
                                         mountpoint,token_id,expires_at,reveal_before,decided_at)
            VALUES ('ancienne','done','{cle}','Ancienne','essai','essai','essai','127.0.0.1',
                    'EXC','ancienjeton1',now(),now(),now())""")
    # Le jeton remis à l’appairage a été renouvelé et a expiré. Celui de COUPE a ensuite été retiré.
    for nom, mp, retrait in (('Renouvelee', 'RENOUV', 'NULL'), ('Coupee', 'COUPE', 'now()')):
        sql(f"""INSERT INTO bases(mountpoint,origin,state,source_user,source_password)
                VALUES ('{mp}','local','active','{mp}','factice');
                INSERT INTO station_tokens(token_id,mountpoint,secret_hash,expires_at,rotated_to,revoked_at) VALUES
                ('{mp}1','{mp}','factice',now()-interval '2 days','{mp}2',NULL),
                ('{mp}2','{mp}','factice',now()-interval '1 day','{mp}3',NULL),
                ('{mp}3','{mp}','factice',NULL,NULL,{retrait});
                INSERT INTO pairing_requests(id,state,station_pub,name,commitment,hub_nonce,ca_fp,peer_ip,
                                             mountpoint,token_id,expires_at,reveal_before,decided_at)
                VALUES ('demande-{mp}','done','{banc.cle_station(nom)[1]}','{nom}','essai','essai','essai',
                        '127.0.0.1','{mp}','{mp}1',now(),now(),now())""")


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
        verifier(sql("SELECT count(*) FROM station_cles WHERE mountpoint='EXC'") == '0',
                 'ancien appairage terminé sans ligne station_cles')
        token = gestion('bases/EXC/station-tokens', {'scopes': ['status:read']})['token']
        verifier(requete(port, 'GET', '/api/v1/station/generations', jeton=token)[0] == 200,
                 'accès effectif avant déliaison')
        retirer('EXC', 'legacy')
        verifier(requete(port, 'GET', '/api/v1/station/generations', jeton=token)[0] == 401,
                 'accès retiré malgré l’absence de clé')
        sql("DELETE FROM pairing_requests WHERE id='ancienne'")
        i = demande('Ancienne', 'EXC')
        verifier(carte(i)['existing_bases'][0]['unlinked'], 'clé ancienne mémorisée sans rendre les accès')
        accepter('Ancienne', i, 'EXC', False)
        verifier(requete(port, 'GET', '/api/v1/station/generations', jeton=token)[0] == 401,
                 'le nouvel accord ne rétablit aucun ancien jeton')

    def renouvele():
        verifier(sql("SELECT count(*) FROM pairing_requests WHERE id LIKE 'demande-%'") == '2', 'anciennes demandes présentes')
        retirer('RENOUV', 'legacy')
        i = demande('Renouvelee', 'RENOUV')
        b = carte(i)['existing_bases'][0]
        verifier(b['linked'] and b.get('unlinked'), 'clé retrouvée après renouvellement du jeton')
        accepter('Renouvelee', i, 'RENOUV', False)
        retirer('COUPE', 'password')
        verifier(sql("SELECT count(*) FROM station_cles WHERE mountpoint='COUPE'") == '0',
                 'aucune clé mémorisée si le dernier jeton est retiré')
        cle = banc.cle_station('Invitee')[1]
        sql(f"""INSERT INTO bases(mountpoint,origin,state) VALUES ('RINV','local','active');
                INSERT INTO station_tokens(token_id,mountpoint,secret_hash,expires_at,rotated_to) VALUES
                ('RINV1','RINV','factice',now()-interval '1 day','RINV2'), ('RINV2','RINV','factice',NULL,NULL);
                INSERT INTO station_invitation_batches(id,body_sha256) VALUES ('renouvele','essai');
                INSERT INTO station_invitations(id,batch_id,station_id,mountpoint,secret_sha256,scopes,expires_at,
                                                state,station_pub,token_id)
                VALUES ('renouvele','renouvele','invitee','RINV',repeat('1',64),'{{status:read}}',now()+interval '1 day',
                        'confirmed','{cle}','RINV1')""")
        retirer('RINV', 'legacy')
        verifier(sql(f"SELECT deliee FROM station_cles WHERE mountpoint='RINV' AND station_pub='{cle}'") == 't',
                 'invitation retrouvée après renouvellement du jeton')

    def sans_publication():
        sql("""INSERT INTO bases(mountpoint,origin,state,source_user,source_password)
               VALUES ('ARC1','local','archived','ARC1','factice'), ('ARC2','local','quarantine','ARC2','factice'),
                      ('ARC3','local','archived','ARC3','factice'), ('ARC4','local','degraded','ARC4','factice');
               INSERT INTO station_tokens(token_id,mountpoint,secret_hash) VALUES ('arc3','ARC3','factice')""")
        genres = {s['mountpoints'][0]: s['kind'] for s in liees() if s['mountpoints'][0].startswith('ARC')}
        verifier(genres == {'ARC3': 'legacy', 'ARC4': 'password'} and not liees('ARC1') and not liees('ARC2'),
                 f'une base arrêtée ne publie pas avec son mot de passe : {genres}')
        retirer('ARC3', 'legacy')
        retirer('ARC4', 'password')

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
        """Le nom vient de la Station : s'il est pris, le Hub n'en invente pas un autre."""
        sql("""INSERT INTO bases(mountpoint,origin,state) VALUES ('EST','local','active')""")
        i = demande('Autre', 'est')
        verifier('suggested_mountpoints' not in carte(i), 'aucun autre nom proposé')
        for corps in ({}, {'exact_mountpoints': True}):
            gestion(f'pairing{i}/accept', dict(corps, mountpoints=['est'], create=True), 409)
        verifier(sql("SELECT string_agg(mountpoint,',') FROM bases WHERE lower(mountpoint) LIKE 'est%'") == 'EST',
                 'aucune base créée')
        rep = gestion(f'pairing{i}/accept', {'mountpoints': ['EST'], 'create': False, 'replace_existing': True})
        verifier(rep['mountpoints'] == ['EST'] and rep['created_base'] is False, 'base existante reprise avec son nom')
        station('Autre', i + '/confirm', {})

    def homonyme_automatique():
        """Validation automatique : un nom pris attend l'administrateur."""
        regles = gestion('pairing/auto')['policy']
        gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')
        try:
            i, corps = ouvrir('Homonyme', 'EST', ip='127.0.0.51')
            verifier(station('Homonyme', i + '/reveal', corps, ip='127.0.0.51')['state'] == 'pending', 'nom pris : attente')
            motifs = carte(i)['auto_checks']['reasons']
            verifier(len(motifs) == 1 and 'déjà pris' in motifs[0] and
                     sql("SELECT count(*) FROM bases WHERE mountpoint LIKE 'EST-%'") == '0', f'motif juste : {motifs}')
            station('Homonyme', i + '/withdraw', {}, ip='127.0.0.51')
            i, corps = ouvrir('Jumeaux', ['DOUBLE', 'double'], pipes=['R1', 'R2'], ip='127.0.0.52')
            verifier(station('Jumeaux', i + '/reveal', corps, ip='127.0.0.52')['state'] == 'pending' and
                     sql("SELECT count(*) FROM bases WHERE lower(mountpoint)='double'") == '0', 'même nom deux fois : attente')
            station('Jumeaux', i + '/withdraw', {}, ip='127.0.0.52')
        finally:
            gestion('pairing/auto', regles, methode='PUT')

    def ancien_suffixe():
        """Base « -2 » d'une version précédente : une fois déliée, la Station retrouve son vrai nom."""
        sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('SGX','local','active')")
        i = demande('Toit', 'SGX-2')
        accepter('Toit', i, 'SGX-2', True)
        i, corps = ouvrir('Toit', 'SGX', pipes=['R1'])
        rep = station('Toit', i + '/reveal', corps)
        verifier(rep['state'] == 'accepted' and station('Toit', i)['hub']['mountpoint'] == 'SGX-2', 'liaison active conservée, rien de coupé')
        station('Toit', i + '/confirm', {})
        retirer('SGX-2')
        i = demande('Toit', 'SGX')
        b = carte(i)['existing_bases'][0]
        verifier(b['mountpoint'] == 'SGX' and not b['linked'] and b['available'], f'vrai nom proposé au remplacement : {b}')
        gestion(f'pairing{i}/accept', {'mountpoints': ['SGX'], 'create': True}, 409)
        rep = gestion(f'pairing{i}/accept', {'mountpoints': ['SGX'], 'replace_existing': True, 'exact_mountpoints': True})
        verifier(rep['mountpoints'] == ['SGX'], 'base SGX reprise par la Station')
        station('Toit', i + '/confirm', {})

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

    def autre_nom():
        """Un autre nom crée une base, toujours après un accord humain."""
        for nom, mp in (('Mobile', 'DEPART'), ('Saisie', 'CRI'), ('Reserve', 'VIEUX'), ('Deux', 'GRANGE')):
            accepter(nom, demande(nom, mp), mp, True)
            if mp != 'VIEUX':
                retirer(mp)
        gestion('bases/VIEUX/state', {'state': 'archived'})
        regles = gestion('pairing/auto')['policy']
        gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')
        try:
            i, corps = ouvrir('Temoin', 'TEMOIN')
            verifier(station('Temoin', i + '/reveal', corps)['state'] == 'accepted', 'validation automatique en marche')
            station('Temoin', i + '/confirm', {})
            for nom, mp in (('Mobile', 'MAST'), ('Reserve', 'NEUF')):
                i = demande(nom, mp)
                verifier(carte(i)['existing_bases'] == [None], f'{mp} annoncé comme nouvelle base')
                accepter(nom, i, mp, True)
        finally:
            gestion('pairing/auto', regles, methode='PUT')
        i = demande('Saisie', 'CRI')
        verifier(carte(i)['existing_bases'][0]['unlinked'], 'nom conservé proposé')
        accepter('Saisie', i, 'CRI-NORD', True)
        # Le récepteur connu change de nom, le nouveau reprend l’ancien.
        i, corps = ouvrir('Deux', ['MAT', 'GRANGE'], pipes=['R1', 'R2'])
        verifier(station('Deux', i + '/reveal', corps)['state'] == 'pending', 'accord humain pour deux récepteurs')
        b = carte(i)['existing_bases']
        verifier(b[0] is None and b[1]['mountpoint'] == 'GRANGE' and b[1]['unlinked'], 'un nom par récepteur')
        rep = gestion(f'pairing{i}/accept', {'mountpoints': ['MAT', 'GRANGE'], 'create': True, 'exact_mountpoints': True})
        verifier(rep['mountpoints'] == ['MAT', 'GRANGE'], 'récepteurs permutés : noms demandés')
        station('Deux', i + '/confirm', {})
        verifier(sql("""SELECT string_agg(pipeline||'='||mountpoint,',' ORDER BY pipeline) FROM station_cles
                 WHERE mountpoint IN ('MAT','GRANGE') AND revoked_at IS NULL""") == 'R1=MAT,R2=GRANGE',
                 'une clé par récepteur')
        verifier(sql("""SELECT count(*) FROM bases WHERE source_password IS NULL AND mountpoint IN ('DEPART','CRI')""") == '2'
                 and sql("SELECT state FROM bases WHERE mountpoint='VIEUX'") == 'archived',
                 'les anciennes bases restent sans accès ou archivées')
        # Un récepteur redemande la base arrêtée d’un autre récepteur de la même Station.
        i, corps = ouvrir('Duo', ['PRE', 'BOIS'], pipes=['R1', 'R2'])
        verifier(station('Duo', i + '/reveal', corps)['state'] == 'pending', 'Duo attend un accord')
        gestion(f'pairing{i}/accept', {'mountpoints': ['PRE', 'BOIS'], 'create': True, 'exact_mountpoints': True})
        station('Duo', i + '/confirm', {})
        # En service avant l’archivage : refuser une base en observation la délierait.
        sql("UPDATE bases SET state='active' WHERE mountpoint IN ('PRE','BOIS')")
        for mp in ('PRE', 'BOIS'):
            gestion(f'bases/{mp}/state', {'state': 'archived'})
        verifier(sql("""SELECT count(*) FROM station_cles WHERE mountpoint IN ('PRE','BOIS')
                 AND revoked_at IS NULL AND NOT deliee""") == '2', 'bases archivées sans déliaison')
        i = demande('Duo', 'BOIS', 'R1')
        for etat in ('archived', 'quarantine'):
            sql(f"UPDATE bases SET state='{etat}' WHERE mountpoint='BOIS'")
            b = carte(i)['existing_bases'][0]
            verifier(b and b['mountpoint'] == 'BOIS' and b['linked'] and b['state'] == etat,
                     f'base du nom demandé reconnue ({etat}) : {b}')
            gestion(f'pairing{i}/accept', {'mountpoints': ['BOIS'], 'create': True}, 409)
            verifier(sql("SELECT count(*) FROM bases WHERE mountpoint LIKE 'BOIS-%'") == '0',
                     f'aucune base suffixée ({etat})')
        # La liaison active du récepteur garde la priorité sur l’archive du nom demandé.
        sql("UPDATE bases SET state='active' WHERE mountpoint='PRE'")
        verifier(carte(i)['existing_bases'][0]['mountpoint'] == 'PRE', 'liaison active prioritaire')
        sql("UPDATE bases SET state='archived' WHERE mountpoint='PRE'")
        # Sur la même demande, un autre nom saisi crée une base.
        accepter('Duo', i, 'BOIS-EST', True)

    def reattribuee():
        """Un nouveau mot de passe confie la base à un autre équipement, même coupé ensuite."""
        accepter('Premiere', demande('Premiere', 'CEDRE'), 'CEDRE', True)
        retirer('CEDRE')
        verifier(gestion('bases/CEDRE/credentials', {})['password'], 'nouveau mot de passe de publication')
        retirer('CEDRE', 'password')
        i = demande('Premiere', 'CEDRE')
        b = carte(i)['existing_bases'][0]
        verifier(not b['linked'] and 'unlinked' not in b, f'base réattribuée non proposée à l’ancienne Station : {b}')
        gestion(f'pairing{i}/accept', {'mountpoints': ['CEDRE'], 'create': True}, 409)
        verifier(sql("SELECT count(*) FROM bases WHERE mountpoint LIKE 'CEDRE-%'") == '0', 'un accord simple ne crée rien')
        station('Premiere', i + '/withdraw', {})

    def reattribuee_automatique():
        """Validation automatique : un récepteur renommé ne dispense pas une clé retirée de l’accord."""
        for nom, mp in (('Seconde', 'TILLEUL'), ('Troisieme', 'HETRE')):
            accepter(nom, demande(nom, mp), mp, True)
            retirer(mp)
        gestion('bases/TILLEUL/credentials', {})
        accepter('Troisieme', demande('Troisieme', 'HETRE', 'renomme'), 'HETRE', False)
        regles = gestion('pairing/auto')['policy']
        gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')
        try:
            # Une adresse par Station : aucun plafond ne doit expliquer l’attente.
            for nom, mp, pipeline, attendu, ip in (('Seconde', 'TILLEUL', 'autre', 'pending', '127.0.0.41'),
                                                   ('Seconde', 'NEUF', 'autre', 'pending', '127.0.0.43'),
                                                   ('Seconde', 'NEUF', 'R1', 'pending', '127.0.0.44'),
                                                   ('Troisieme', 'CHARME', 'autre', 'accepted', '127.0.0.42')):
                i, corps = ouvrir(nom, mp, pipes=[pipeline], ip=ip)
                etat = station(nom, i + '/reveal', corps, ip=ip)['state']
                verifier(etat == attendu, f'{mp} : {etat}, attendu {attendu}')
                if attendu == 'pending':
                    motifs = carte(i)['auto_checks']['reasons']
                    verifier(len(motifs) == 1 and 'accès de cette Station' in motifs[0], f'{mp} : motif juste, {motifs}')
                station(nom, i + ('/confirm' if attendu == 'accepted' else '/withdraw'), {}, ip=ip)
            verifier(sql("SELECT count(*) FROM bases WHERE mountpoint LIKE 'TILLEUL-%'") == '0',
                     'aucune base suffixée sans accord')
        finally:
            gestion('pairing/auto', regles, methode='PUT')

    def ligne_presente():
        """La clé attestée a déjà une ligne retirée sans déliaison, sur cette base ou sur une autre."""
        for nom, mp, autre in (('Presente', 'FRENE', 'FRENE'), ('Ailleurs', 'ERABLE', 'SAULE')):
            cle = banc.cle_station(nom)[1]
            sql(f"""INSERT INTO bases(mountpoint,origin,state) SELECT DISTINCT unnest(ARRAY['{mp}','{autre}']),'local','active';
                    INSERT INTO station_tokens(token_id,mountpoint,secret_hash) VALUES ('{mp}1','{mp}','factice');
                    INSERT INTO pairing_requests(id,state,station_pub,name,commitment,hub_nonce,ca_fp,peer_ip,
                                                 mountpoint,token_id,expires_at,reveal_before,decided_at)
                    VALUES ('demande-{mp}','done','{cle}','{nom}','essai','essai','essai','127.0.0.1',
                            '{mp}','{mp}1',now(),now(),now());
                    INSERT INTO station_cles(station_pub,pipeline,mountpoint,revoked_at) VALUES ('{cle}','','{autre}',now())""")
            retirer(mp, 'legacy')
            verifier(sql(f"SELECT mountpoint,deliee FROM station_cles WHERE station_pub='{cle}'") ==
                     f"{autre}|{'t' if autre == mp else 'f'}", f'{mp} : la clé qui tenait la base, et elle seule, est déliée')

    def casse():
        accepter('Orme', demande('Orme', 'ORME'), 'ORME', True)
        i = demande('Remplacante', 'orme')
        corps = {'mountpoints': ['orme'], 'create': True, 'exact_mountpoints': True}
        gestion(f'pairing{i}/accept', corps, 409)
        rep = gestion(f'pairing{i}/accept', dict(corps, replace_existing=True))
        verifier(rep['mountpoints'] == ['ORME'] and rep['created_base'] is False,
                 'nom confirmé en minuscules : même base, avec son nom d’origine')
        station('Remplacante', i + '/confirm', {})

    def place_rendue():
        """Une base en observation puis déliée rend sa place aux acceptations automatiques."""
        regles = gestion('pairing/auto')['policy']
        gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')

        def automatique(nom, mp, etat, ip):
            i, corps = ouvrir(nom, mp, ip=ip)
            verifier(station(nom, i + '/reveal', corps, ip=ip)['state'] == etat, f'{mp} : {etat}, attendu')
            station(nom, i + ('/confirm' if etat == 'accepted' else '/withdraw'), {}, ip=ip)

        try:
            automatique('Observee', 'FOUGERE', 'accepted', '127.0.0.31')
            # Les autres places, dont une base inscrite sans appairage, donc sans clé mémorisée.
            sql("""WITH t AS (INSERT INTO bases(mountpoint,origin,state,source_user,source_password)
                     SELECT 'FILE'||n,'local','validation','FILE'||n,'factice' FROM generate_series(1,10-(
                       SELECT count(*)::int FROM bases_en_attente WHERE NOT apres_position)) n RETURNING mountpoint)
                   INSERT INTO base_attente(mountpoint) SELECT mountpoint FROM t""")
            automatique('Onzieme', 'MOUSSE', 'pending', '127.0.0.32')
            retirer('FOUGERE')
            automatique('Onzieme', 'MOUSSE', 'accepted', '127.0.0.32')
            automatique('Douzieme', 'LIERRE', 'pending', '127.0.0.33')
            retirer('FILE1', 'password')
            automatique('Douzieme', 'LIERRE', 'accepted', '127.0.0.33')
            automatique('Treizieme', 'RONCE', 'pending', '127.0.0.34')
            verifier(sql("SELECT count(*) FROM bases_en_attente WHERE mountpoint IN ('FOUGERE','FILE1')") == '2',
                     'les bases déliées restent à l’écart des rovers')
        finally:
            gestion('pairing/auto', regles, methode='PUT')
            sql("DELETE FROM bases WHERE mountpoint LIKE 'FILE%'")

    def migration():
        ecarts = json.loads((Path(__file__).resolve().parents[1] / 'banc/ecarts_c.json').read_text())
        critere = "version = 198 AND description = 'station deliee'"
        entrees = [e for e in ecarts['tables']['_sqlx_migrations'] if e['ou'] == critere]
        verifier(len(entrees) == 1 and entrees[0]['requise'] is True and
                 sql('SELECT count(*) FROM _sqlx_migrations WHERE ' + critere) == '1',
                 'une seule migration 0198, déclarée et requise')

    echecs = []
    for test in (ancien, renouvele, invitation, sans_publication, mot_de_passe, lambda: archives('CAP', True),
                 lambda: archives('LAC', False), homonyme, homonyme_automatique,
                 ancien_suffixe, migration, recepteur, autre_nom,
                 reattribuee, reattribuee_automatique, ligne_presente, casse, place_rendue):
        try:
            test()
        except (AssertionError, KeyError, IndexError, RuntimeError) as e:
            echecs.append(f'{test.__name__} : {e}')
            sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending')")
    if echecs:
        raise AssertionError('\n'.join(echecs))
