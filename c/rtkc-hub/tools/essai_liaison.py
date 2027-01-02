#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrat 20. Stations simulées sur une boucle locale et horodatages fabriqués."""
import base64
import hashlib
import http.client
import json
import os
import secrets
import ssl
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
from essai_noms_montages_http import socle, requete, verifier, login  # noqa: E402
from liaison_delier import delier, publication_locale  # noqa: E402
from liaison_parcours import anciens_parcours, avant_liaisons  # noqa: E402
from liaison_observation import position  # noqa: E402
from liaison_releve import releve  # noqa: E402
import banc  # noqa: E402


def jouer(d, publication=None, anciens=False):
    url = os.environ['MH_PUB_DB_URL']
    db = 'essai_parcours' if anciens else 'essai_delier' if publication else 'essai_liaison'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')
    port = socle.port_libre()
    mdp = secrets.token_urlsafe(24)

    def demarrer():
        return socle.Hub(Path(sys.argv[1]).resolve(), url, db, d,
                         {'ADMIN_PASSWORD': mdp, 'HUB_TLS_BIND': f'127.0.0.1:{port}',
                          'HUB_TLS_SANS': '127.0.0.1,hub.exemple.fr', 'HUB_TLS_ADMIN': 'vpn',
                          'HUB_TLS_PORT': '9443', **(publication or {})})

    def sql(texte):
        return socle.psql(url, db, texte)

    def gestion(chemin='', corps=None, statut=200, methode=None):
        s, reponse = requete(h.port, methode or ('GET' if corps is None else 'POST'),
                             '/api/v1/' + (chemin or 'pairing'), corps, jeton=admin)
        verifier(s == statut, f'administration {chemin} : {s}, attendu {statut}')
        return reponse

    def station(nom, chemin='', objet=None, statut=200, ip='127.0.0.1'):
        methode = 'GET' if objet is None else 'POST'
        chemin = '/api/v1/pairing' + chemin
        contenu = b'' if objet is None else json.dumps(objet).encode()
        entetes = {'Content-Type': 'application/json'}
        if chemin != '/api/v1/pairing':
            t = str(int(time.time()))
            message = f'rtkc-pairing-v1 {methode} {chemin} {t} {hashlib.sha256(contenu).hexdigest()}'
            entetes.update({'X-Pairing-Time': t, 'X-Pairing-Signature': banc.signer_station(nom, message.encode())})
        client = http.client.HTTPSConnection('127.0.0.1', port, context=ctx, timeout=30, source_address=(ip, 0))
        try:
            client.request(methode, chemin, body=contenu, headers=entetes)
            r = client.getresponse()
            verifier(r.status == statut, f'{nom} {methode} : {r.status}, attendu {statut}')
            if statut == 429:
                verifier(int(r.getheader('Retry-After', '0')) > 0, 'délai de reprise')
            return json.loads(r.read())
        finally:
            client.close()

    def ouvrir(nom, mp='EXA', longue=True, ip='127.0.0.1', statut=201, pipes=('R1',)):
        nonce = secrets.token_bytes(16)
        corps = {'name': nom, 'station_pub': banc.cle_station(nom)[1], 'mountpoints': mp if isinstance(mp, list) else [mp] if mp else [],
                 'commit': hashlib.sha256(nonce).hexdigest(), 'pipelines': list(pipes)}
        if longue:
            corps['wait'] = True
        v = station(nom, objet=corps, statut=statut, ip=ip)
        return '/' + v['id'] if statut == 201 else v.get('error'), {'station_nonce': base64.b64encode(nonce).decode()}

    def demander(nom, mp='EXA', ip='127.0.0.1', etat='pending', longue=True):
        ident, corps = ouvrir(nom, mp, longue, ip)
        v = station(nom, ident + '/reveal', corps, ip=ip)
        verifier(v['state'] == etat and v['code'], f'{nom} : {etat} et code de compatibilité')
        return ident

    def accepter(ident, mp='EXA', **opts):
        return gestion(f'pairing{ident}/accept', {'mountpoint': mp, 'create': True, **opts})

    def ligne(ident, colonne):
        return sql(f"SELECT {colonne} FROM pairing_requests WHERE id='{ident[1:]}'")

    def actifs(mp):
        return sql(f"SELECT count(*) FROM station_tokens WHERE mountpoint='{mp}' AND revoked_at IS NULL")

    def cles(mp):
        return sql(f"SELECT count(*) FROM station_cles WHERE mountpoint='{mp}' AND revoked_at IS NULL")

    def nouvelle(nom, mp, **opts):
        ident = demander(nom, mp)
        accepter(ident, mp, **opts)
        station(nom, ident + '/confirm', {})
        return ident

    def retraits(regles):
        """Un retrait d'accès arrête aussi les liaisons en cours."""
        sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending');"
            " DELETE FROM bases WHERE mountpoint LIKE 'FILE%'")
        # Retrait entre l'acceptation d'une reprise et sa confirmation.
        premier = nouvelle('Retrait1', 'RET1')
        reprise = demander('Retrait1', 'RET1', etat='accepted')
        gestion(f"station-tokens/{ligne(premier, 'token_id')}", methode='DELETE')
        verifier(station('Retrait1', reprise + '/confirm', {}, 409)['error'] == 'bad_state' and
                 ligne(reprise, 'state') == 'cancelled' and actifs('RET1') == '0' and cles('RET1') == '0',
                 'retrait avant confirmation : liaison arrêtée, aucun accès')
        demander('Retrait1', 'RET1')
        # Retrait pendant qu'une reprise s'exécute : la ligne de la base est tenue un instant.
        premier = nouvelle('Retrait2', 'RET2')
        rep = {}
        fils = [threading.Thread(target=sql, args=("BEGIN; SELECT 1 FROM bases WHERE mountpoint='RET2' FOR UPDATE;"
                                                   " SELECT pg_sleep(5); COMMIT",)),
                threading.Thread(target=lambda: rep.update(id=demander('Retrait2', 'RET2', etat='accepted')))]
        for f in fils:
            f.start()
            time.sleep(1.5)
        gestion(f"station-tokens/{ligne(premier, 'token_id')}", methode='DELETE')
        for f in fils:
            f.join()
        station('Retrait2', rep['id'] + '/confirm', {}, 409)
        verifier(actifs('RET2') == '0' and cles('RET2') == '0', 'retrait pendant une reprise : aucun accès')
        # Annuler une ancienne validation automatique ne touche que la Station de cette demande.
        def automatique(oui):
            gestion('pairing/auto', dict(regles, enabled=oui), methode='PUT')

        automatique(True)
        ancienne = demander('Annule1', 'ANN1', etat='accepted')
        station('Annule1', ancienne + '/confirm', {})
        automatique(False)
        nouvelle('Annule2', 'ANN1', replace_existing=True)
        gestion(f'pairing{ancienne}/cancel', {})
        verifier(actifs('ANN1') == '1' and cles('ANN1') == '1', 'la Station remplaçante garde son accès et sa clé')
        reprise = demander('Annule2', 'ANN1', etat='accepted')
        station('Annule2', reprise + '/confirm', {})
        automatique(True)
        ancienne = demander('Annule3', 'ANN3', etat='accepted')
        station('Annule3', ancienne + '/confirm', {})
        reprise = demander('Annule3', 'ANN3', etat='accepted')
        gestion(f'pairing{ancienne}/cancel', {})
        station('Annule3', reprise + '/confirm', {}, 409)
        verifier(actifs('ANN3') == '0' and cles('ANN3') == '0', 'annulation avant confirmation : aucun accès')
        automatique(False)
        sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending')")

    def demandes():
        """Révélation tardive, noms proposés non valables, adresse donnée aux Stations."""
        for longue in (True, False):
            ident, corps = ouvrir('Tardive', 'TARD', longue)
            sql(f"UPDATE pairing_requests SET reveal_before=now()-interval '1 second' WHERE id='{ident[1:]}'")
            verifier(station('Tardive', ident + '/reveal', corps, 409)['error'] == 'too_late',
                     f'révélation tardive, attente prolongée {longue}')
        ident = demander('Tardive', 'TARD')
        sql(f"UPDATE pairing_requests SET expires_at=now()-interval '1 second',"
            f" reveal_before=now()-interval '1 second' WHERE id='{ident[1:]}'")
        verifier(station('Tardive', ident + '/reveal', {'station_nonce': 'AA=='}, 409)['error'] == 'bad_state',
                 'demande révélée puis expirée : état refusé')
        verifier(ouvrir('Nom', 'Base maison', longue=False, statut=400)[0] == 'invalid_pipelines',
                 'ancienne demande : règle inchangée')
        ident = demander('Nom', 'Base maison')
        verifier(ligne(ident, 'proposed') == '{}' and ligne(ident, 'pipelines') == '{R1}', 'nom non valable : aucun nom')
        verifier(accepter(ident, 'MAISON')['mountpoint'] == 'MAISON', 'nom choisi à l’accord')
        ident, corps = ouvrir('Noms', ['Forêt', 'TOIT'], pipes=('R1', 'R2'))
        station('Noms', ident + '/reveal', corps)
        verifier(ligne(ident, 'proposed') == '{"",TOIT}', 'chaque récepteur garde sa place')
        verifier(accepter(ident, None, mountpoints=['FORET', 'TOIT'])['mountpoints'] == ['FORET', 'TOIT'],
                 'deux récepteurs reliés')
        ouvrir('Noms', ['A1', 'B1'], pipes=('R1', 'R2', 'R3'), statut=400)
        annonce = requete(h.port, 'GET', '/.well-known/rtkc-hub')[1]
        verifier(gestion()['station_url'] == annonce['pairing_url'] == 'https://hub.exemple.fr:9443' and
                 annonce['pairing_port'] == port, 'port publié dans les adresses, port d’écoute inchangé')
        compose = (ICI.parents[2] / 'docker-compose.yml').read_text(encoding='utf-8')
        verifier('HUB_TLS_PORT: ${HUB_TLS_PORT:-8443}' in compose, 'port publié transmis au service')

    if anciens:
        avant_liaisons(d, Path(sys.argv[1]).resolve(), socle.url_pour(url, db), sql)
    h = demarrer()
    try:
        verifier(h.attendre(), 'hub démarré')
        ctx = ssl.create_default_context(cafile=str(d / 'tls' / 'ca.pem'))
        s, auth = login(h.port, 'admin', mdp, '127.0.0.1')
        verifier(s == 200, 'accès local')
        admin = auth['token']
        regles = gestion('pairing/auto')['policy']
        verifier(not regles['enabled'] and regles['max_per_day'] == 10 and regles['max_per_ip_per_day'] == 3,
                 'automatisme éteint et plafonds')
        verifier((regles['max_pending'], regles['max_pending_per_ip'], regles['max_observed']) == (100, 3, 10), 'nombre de places')
        configuration = Path(h.env_hubctl['CASTER_CONFIG_DIR'])
        fichier = configuration / 'caster.yaml'
        param = f"rover_auth_file: {configuration}/rover.auth\n"
        fichier.write_text(param)
        if anciens:
            anciens_parcours(d, h.port, sql, gestion, ouvrir, station)
            return
        if publication:
            delier(d, h.port, admin, sql, gestion, ouvrir, station)
            releve(d, sql, h.env_hubctl, Path(sys.argv[1]).resolve())
            return
        a = demander('Nord')
        verifier(ligne(a, "expires_at>now()+interval '6 days' AND token IS NULL") == 't' and
                 sql('SELECT count(*) FROM bases') == '0', 'aucune base avant accord')
        sql(f"UPDATE pairing_requests SET created_at=now()-interval '25 minutes',expires_at=now()+interval '1 minute' WHERE id='{a[1:]}'")
        verifier(h.arreter() == 0, 'arrêt avec demande')
        h = demarrer()
        verifier(h.attendre(), 'reprise sur la même base')
        admin = login(h.port, 'admin', mdp, '127.0.0.1')[1]['token']
        verifier(station('Nord', a)['state'] == 'pending' and
                 ligne(a, "expires_at>now()+interval '6 days'") == 't', 'attente prolongée après redémarrage')
        b, corps = ouvrir('Nord')
        verifier(ligne(a, 'state') == 'pending', 'ouverture sans effet sur la précédente')
        station('Nord', b + '/reveal', corps)
        v = gestion()
        verifier([x['id'] for x in v['requests'] if x['state'] == 'pending'] == [b[1:]]
                 and ligne(a, 'state') == 'cancelled', 'une seule demande après la révélation')
        premier = accepter(b)
        verifier(premier['created_base'] and ligne(b, "expires_at BETWEEN now()+interval '59 minutes' AND now()+interval '1 hour'") == 't',
                 'accord et remise une heure')
        verifier(gestion()['observations'][0]['reason'] and sql("SELECT apres_position FROM base_attente WHERE mountpoint='EXA'") == 't',
                 'accord humain mémorisé et motif visible')
        bloc = station('Nord', b)['hub']['bases'][0]
        verifier(bloc['source_password'] and bloc['token'] and bloc['pipeline'] == 'R1', 'publication avant toute position')
        station('Nord', b + '/confirm', {})
        station('Nord', b + '/confirm', {})
        verifier(sql("SELECT count(*) FROM station_cles WHERE mountpoint='EXA' AND pipeline='R1'") == '1', 'clé liée')
        c = demander('Nord', 'ALIAS', ip='127.0.0.2', etat='accepted')
        verifier(station('Nord', c)['hub']['mountpoint'] == 'EXA' and
                 sql("SELECT count(*) FROM station_tokens WHERE mountpoint='EXA' AND revoked_at IS NULL") == '2',
                 'même base à une autre adresse, continuité jusqu’à confirmation')
        verifier(ligne(c, "decided_how IS NULL AND decided_by='reconnexion'") == 't',
                 'reconnexion distincte des créations automatiques')
        verifier(gestion('pairing/auto')['auto_today'] == 0, 'la reprise ne consomme aucune place du jour')
        gestion(f'pairing{c}/cancel', {}, 409)
        station('Nord', c + '/confirm', {})
        verifier(sql("SELECT token_id FROM station_tokens WHERE mountpoint='EXA' AND revoked_at IS NULL") == ligne(c, 'token_id'),
                 'seul le nouveau jeton reste')
        sans = demander('Nord', None, etat='accepted')
        verifier(station('Nord', sans)['hub']['mountpoint'] == 'EXA', 'clé connue sans proposition de nom')
        station('Nord', sans + '/confirm', {})
        x = demander('Sud', 'exa')
        gestion(f'pairing{x}/accept', {'mountpoint': 'EXA'}, 400)
        gestion(f'pairing{x}/accept', {'mountpoint': 'exa', 'create': True}, 409)
        verifier(sql("SELECT count(*) FROM bases WHERE lower(mountpoint) LIKE 'exa%'") == '1' and
                 sql("SELECT source_password FROM bases WHERE mountpoint='EXA'") == bloc['source_password'],
                 'nom pris sans distinction de casse : aucun nom inventé, publication conservée')
        station('Sud', x + '/withdraw', {})
        x = demander('Sud', 'exa-2')
        verifier(accepter(x, 'exa-2')['mountpoint'] == 'exa-2', 'nom changé dans la Station : repris tel quel')
        sql(f"UPDATE pairing_requests SET expires_at=now()-interval '2 hours' WHERE id='{x[1:]}'")
        y = demander('Sud', 'exa', etat='accepted')
        verifier(station('Sud', y)['hub']['mountpoint'] == 'exa-2', 'reprise après expiration de la remise')
        station('Sud', y + '/confirm', {})
        # État de chaque nom proposé, dans l'ordre des récepteurs.
        sql("""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,peer_ip,expires_at,reveal_before,
               proposed,pipelines) SELECT 'noms',state,station_pub,'essai','essai','essai','192.0.2.1',now()+interval '1 hour',now(),
               '{autre,Exa-2,LIBRE,""}','{R1,R2,R3,R4}' FROM (SELECT 'pending' state,station_pub FROM station_cles
               WHERE mountpoint='EXA') s""")
        etats = next(r for r in gestion()['requests'] if r['id'] == 'noms')['existing_bases']
        verifier(etats == [{'mountpoint': 'EXA', 'state': 'validation', 'available': True, 'linked': True},
                           {'mountpoint': 'exa-2', 'state': 'validation', 'available': True, 'linked': False}, None, None],
                 f'état de chaque nom proposé : {etats}')
        gestion('bases/exa-2/state', {'state': 'archived'})
        etats = next(r for r in gestion()['requests'] if r['id'] == 'noms')['existing_bases']
        verifier(etats[1] == {'mountpoint': 'exa-2', 'state': 'archived', 'available': False, 'linked': False},
                 'base archivée signalée')
        sql("DELETE FROM pairing_requests WHERE id='noms'")
        demander('Sud', 'exa')
        sql("UPDATE bases SET state='quarantine' WHERE mountpoint='EXA'")
        demander('Nord')
        verifier(sql("SELECT state FROM bases WHERE mountpoint='EXA'") == 'quarantine', 'suspension conservée')
        sql("UPDATE bases SET state='active' WHERE mountpoint='EXA'")
        z = demander('Est')
        accepter(z, replace_existing=True)
        verifier(sql("SELECT source_password FROM bases WHERE mountpoint='EXA'") != bloc['source_password'] and
                 sql("SELECT count(*) FROM station_tokens WHERE mountpoint='EXA' AND revoked_at IS NULL") == '1',
                 'remplacement explicite et renouvellement des accès')
        station('Est', z + '/confirm', {})
        sql("UPDATE pairing_requests SET expires_at=now()-interval '7 days' WHERE state='pending'")
        verifier(not any(r['state'] == 'pending' for r in gestion()['requests']), 'expiration sans contact')
        old = demander('Ancienne', 'HIST', longue=False)
        verifier(ligne(old, "expires_at-created_at=interval '10 minutes'") == 't', 'ancien délai')
        accepter(old, 'HIST', code=ligne(old, 'code'))
        station('Ancienne', old + '/confirm', {})
        fichier.write_text('')
        gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')
        differe = demander('Ouest', 'AUT')
        verifier(sql("SELECT count(*) FROM bases WHERE mountpoint='AUT'") == '0', 'fichier des droits attendu')
        fichier.write_text(param)
        verifier(station('Ouest', differe)['state'] == 'pending', 'pas de réexamen prématuré')
        sql(f"UPDATE pairing_requests SET updated_at=now()-interval '11 minutes' WHERE id='{differe[1:]}'")
        verifier(station('Ouest', differe)['state'] == 'accepted' and
                 sql("SELECT apres_position FROM base_attente WHERE mountpoint='AUT'") == 'f',
                 'réexamen et attente du clic de mise en service')
        demander('Nord')
        verifier(sql("SELECT count(*) FROM bases WHERE lower(mountpoint) LIKE 'exa%'") == '2',
                 'ancienne clé remplacée en attente même avec le réglage automatique')
        verifier(sql("SELECT count(*) FROM station_tokens WHERE mountpoint='EXA' AND revoked_at IS NULL") == '1',
                 'un seul accès pour la nouvelle Station')
        station('Ouest', differe + '/confirm', {})
        position(sql, 'AUT')
        verifier(gestion()['observations'][-1].get('reason') is None, 'position disponible')
        gestion('bases/AUT/state', {'state': 'active'})
        gestion('pairing/auto', dict(regles, enabled=False), methode='PUT')
        sql("UPDATE pairing_requests SET state='cancelled' WHERE state='pending'")
        verifier('AUT' in gestion()['in_service'], 'base en service visible après validation')
        gestion(f'pairing{differe}/cancel', {})
        verifier(sql("SELECT state FROM bases WHERE mountpoint='AUT'") == 'active',
                 'annulation distincte de la suspension')
        retour = demander('Ouest', 'AUT')
        verifier(ligne(retour, 'state') == 'pending', 'accord nécessaire après annulation')
        station('Ouest', retour + '/withdraw', {})

        # Échéance naturelle et décision de l’opérateur sont deux événements distincts.
        sql("UPDATE station_tokens SET expires_at=now()-interval '1 second' WHERE mountpoint='EXA'")
        reprise = demander('Est', 'EXA', etat='accepted')
        station('Est', reprise + '/confirm', {})
        identifiant = ligne(reprise, 'token_id')
        gestion(f'station-tokens/{identifiant}', methode='DELETE')
        autre = demander('Est', 'AUTRE')
        verifier(ligne(autre, 'state') == 'pending', 'accord nécessaire après retrait explicite')
        verifier(accepter(autre, 'AUTRE')['mountpoint'] == 'AUTRE', 'nouveau nom après accord')
        station('Est', autre + '/confirm', {})
        verifier(sql("SELECT count(*) FROM station_cles WHERE mountpoint='AUTRE' AND revoked_at IS NULL") == '1',
                 'nouvelle attribution confirmée')
        retour = demander('Sud', 'exa-2')
        gestion(f'pairing{retour}/accept', {'mountpoint': 'exa-2', 'create': True}, 409)
        verifier(sql("SELECT count(*) FROM bases WHERE lower(mountpoint)='exa-3'") == '0',
                 'la même Station doit réactiver sa base archivée avant l’accord')
        station('Sud', retour + '/withdraw', {})
        # Remplir uniquement les places sans accord humain.
        sql("""WITH t AS (INSERT INTO bases(mountpoint,origin,state)
             SELECT 'FILE'||n,'local','validation' FROM generate_series(1,10) n RETURNING mountpoint)
             INSERT INTO base_attente(mountpoint) SELECT mountpoint FROM t""")
        humain = demander('Choix', 'MANUEL')
        verifier(accepter(humain, 'MANUEL')['created_base'], 'accord humain hors plafond')
        verifier(sql("SELECT count(*) FROM bases_en_attente WHERE NOT apres_position") == '10',
                 'les dix places partagées restent comptées séparément')
        for i in range(3):
            demander(f'File{i}', f'REQ{i}')
        ident, corps = ouvrir('File3')
        station('File3', ident + '/reveal', corps, 429)
        sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending')")
        # Frontière de la file fabriquée en une seule écriture locale.
        sql("""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,peer_ip,
               expires_at,reveal_before)
               SELECT 'file-'||n,'pending','pub-'||n,'essai','essai','essai','192.0.2.'||n,
               now()+interval '1 hour',now()+interval '2 minutes' FROM generate_series(1,99) n""")
        demander('Centieme', 'FIN100')
        ident, corps = ouvrir('Suivante')
        station('Suivante', ident + '/reveal', corps, 429)
        verifier(sql("SELECT count(*) FROM pairing_requests WHERE state='pending'") == '100',
                 'la centième demande est admise et la suivante attend')
        sql("UPDATE pairing_requests SET state='cancelled' WHERE state IN ('opened','pending')")
        for i in range(10):
            ouvrir(f'Ouverture{i}', ip=f'127.0.0.{i+1}')
        sql("""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,peer_ip,
               expires_at,reveal_before)
               SELECT 'ouverte-'||n,'opened','pub-'||n,'essai','essai','essai','192.0.2.'||n,
               now()+interval '1 hour',now()+interval '2 minutes' FROM generate_series(1,89) n""")
        ouvrir('Centieme', ip='127.0.1.1')
        ouvrir('Suivante', ip='127.0.2.1', statut=429)
        verifier(sql("SELECT count(*) FROM pairing_requests WHERE state='opened'") == '100', 'plafond des ouvertures')
        retraits(regles)
        demandes()
    finally:
        banc.oublier_station()
        verifier(h.arreter() == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'liaison')
        verifier(not socle.ECHECS, 'aucune erreur des assainisseurs')


if __name__ == '__main__':
    if not sys.argv[2:]:
        with tempfile.TemporaryDirectory() as dossier:
            jouer(Path(dossier))
    for mode in ('--delier', '--parcours'):
        if not sys.argv[2:] or sys.argv[2:] == [mode]:
            with tempfile.TemporaryDirectory() as dossier:
                with publication_locale(Path(dossier), Path(sys.argv[1]).resolve()) as publication:
                    jouer(Path(dossier), publication, mode == '--parcours')
