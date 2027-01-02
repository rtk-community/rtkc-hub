# SPDX-License-Identifier: AGPL-3.0-or-later
"""Délier une Station à deux récepteurs, puis rendre les mêmes bases après accord.

Essai inclus dans check-liaison. Pour le jouer seul après compilation des deux binaires :
tools/base_jetable.sh python3 -I tools/essai_liaison.py build/mh-backoffice-san --delier
"""
import datetime
import json
import uuid
import secrets
from contextlib import contextmanager

from essai_moderation_caster import faux_caster
from essai_noms_montages_http import login, requete, verifier
from liaison_observation import position


@contextmanager
def publication_locale(d, binaire):
    """Seul le service simulé sur 127.0.0.1 reçoit les ordres du Hub jetable."""
    (d / 'publication').mkdir()
    (d / 'prive').mkdir(mode=0o700)
    service, port, journal = faux_caster(binaire.parent / 'faux-caster', d / 'simulation')
    try:
        yield {'CASTER_ADM_PORT': str(port), 'CASTER_CONFIG_DIR': str(d / 'publication'),
               'MH_RUN_DIR': str(d / 'prive')}
    finally:
        service.terminate()
        service.wait(timeout=10)
        journal.close()


def delier(d, port, admin, sql, gestion, ouvrir, station):
    noms = ['DUNE1', 'DUNE2']
    chemin = 'bases/DUNE2/unlink-station'
    liste = 'pairing/linked'

    def appeler(jeton, route, statut, corps=None):
        methode = 'GET' if corps is None else 'POST'
        s, rep = requete(port, methode, '/api/v1/' + route, corps, jeton=jeton)
        verifier(s == statut, f'{methode} {route} : {s}, attendu {statut}')
        return rep

    def compte(role):
        nom = 'liaison-' + role
        secret = secrets.token_urlsafe(24)
        utilisateur = gestion('users', {'username': nom, 'password': secret, 'role': role})
        s, auth = login(port, nom, secret, '127.0.0.1')
        verifier(s == 200, f'connexion {role}')
        return utilisateur['id'], auth['token']

    def demander(nom, bases):
        pipes = ['R1', 'R2'][:len(bases)]
        ident, corps = ouvrir(nom, bases, pipes=pipes)
        rep = station(nom, ident + '/reveal', corps)
        verifier(rep['state'] == 'pending', f'{nom} attend un accord humain')
        return ident

    def accepter(nom, ident, bases, creation):
        rep = gestion(f'pairing{ident}/accept', {'mountpoints': bases, 'create': True})
        verifier(rep['mountpoints'] == bases and rep['created_base'] is creation,
                 f'{nom} : noms attribués, création attendue = {creation}')
        blocs = station(nom, ident)['hub']['bases']
        verifier([(b['mountpoint'], b['pipeline']) for b in blocs] ==
                 list(zip(bases, ['R1', 'R2'])), f'{nom} : mêmes noms par récepteur')
        station(nom, ident + '/confirm', {})
        return blocs

    def acces(blocs, actif):
        for b in blocs:
            mp = b['mountpoint']
            rep = appeler(b['token'], 'station/generations', 200 if actif else 401)
            verifier(rep['mountpoint'] == mp if actif else rep['code'] == 'token_revoked',
                     f'{mp} : jeton {"actif" if actif else "retiré"}')

            if not actif:
                cle = str(uuid.uuid4())
                mesure = {'api_version': '1.0', 'mountpoint': mp, 'sample_id': cle, 'time_scale': 'UTC',
                          'observed_at_utc': datetime.datetime.now(datetime.timezone.utc).isoformat().replace('+00:00', 'Z'),
                          'host': {'cpu': 0.5}}
                statut, rep = requete(port, 'POST', '/api/v1/station/telemetry', mesure, jeton=b['token'],
                                      entetes={'Idempotency-Key': cle, 'If-Match': '"0"'})
                verifier(statut == 401 and rep['code'] == 'token_revoked',
                         f'{mp} : envoi de télémétrie refusé avec les anciens accès')
                verifier(sql(f"SELECT count(*) FROM telemetry WHERE mountpoint='{mp}'") == '0',
                         f'{mp} : aucune télémétrie enregistrée après retrait')

    def publication(blocs):
        lignes = (d / 'publication' / 'source.auth').read_text().splitlines()
        droits = {}
        for b in blocs:
            mp = b['mountpoint']
            entree = [l for l in lignes if l.startswith(mp + ':')]
            verifier(len(entree) == 1 and entree[0].startswith(f"{mp}:{b['source_user']}:") and
                     b['source_password'] and sql(f"SELECT source_password FROM bases WHERE mountpoint='{mp}'")
                     == b['source_password'], f'{mp} : accès de publication présent')
            droits[mp] = entree[0]
        return droits

    def sans_liaison():
        verifier(not gestion(liste + '?mountpoint=DUNE1')['stations'] and
                 not gestion(liste + '?mountpoint=DUNE2')['stations'], 'les deux liaisons ont disparu')
        verifier(sql("""SELECT count(*) FROM bases b WHERE b.mountpoint IN ('DUNE1','DUNE2')
                        AND b.source_password IS NULL AND b.api_token_hash IS NULL
                        AND NOT EXISTS (SELECT FROM station_tokens t
                                        WHERE t.mountpoint=b.mountpoint AND t.revoked_at IS NULL)
                        AND NOT EXISTS (SELECT FROM station_cles c
                                        WHERE c.mountpoint=b.mountpoint AND c.revoked_at IS NULL)""") == '2',
                 'les deux bases restent, sans accès ni clé active')
        lignes = (d / 'publication' / 'source.auth').read_text().splitlines()
        verifier(not any(l.startswith(('DUNE1:', 'DUNE2:')) for l in lignes),
                 'les deux publications sont retirées de la configuration')

    def historique():
        return sql("""SELECT b.mountpoint,b.created_at,b.identifier,b.owner_id,q.id,q.at,q.msg_counts
                      FROM bases b JOIN stream_qc q USING(mountpoint)
                      WHERE b.mountpoint IN ('DUNE1','DUNE2') ORDER BY b.mountpoint,q.id""")

    def liaison():
        rep = gestion(liste + '?mountpoint=DUNE2')['stations']
        verifier(len(rep) == 1 and rep[0]['name'] == 'Polder' and sorted(rep[0]['mountpoints']) == noms,
                 'le filtre sur le deuxième nom renvoie la Station avec ses deux noms')
        verifier(rep == appeler(operateur, liste + '?mountpoint=DUNE1', 200)['stations'],
                 'les deux noms donnent la même Station à l’opérateur')
        return {'station_id': rep[0]['station_id']}

    proprio, proprietaire = compte('owner')
    _, lecteur = compte('viewer')
    _, operateur = compte('operator')
    anciens = accepter('Polder', demander('Polder', noms), noms, True)
    voisins = accepter('Voisine', demander('Voisine', ['EST']), ['EST'], True)
    sql(f"""UPDATE bases SET owner_id={int(proprio)}, identifier='Repère '||mountpoint
            WHERE mountpoint IN ('DUNE1','DUNE2')""")
    for mp in noms:
        position(sql, mp)
        gestion(f'bases/{mp}/state', {'state': 'active'})
    temoins = historique()
    verifier(len(temoins.splitlines()) == 2, 'une observation historique par base')
    premiere = liaison()
    sql("DELETE FROM pairing_requests WHERE state='done' AND name='Polder'")
    verifier(liaison() == premiere, 'nom et liaison conservés après purge des anciennes demandes')
    stations = gestion(liste)['stations']
    verifier(sorted(s['name'] for s in stations) == ['Polder', 'Voisine'], 'une ligne par Station')
    voisine = next(s for s in stations if s['name'] == 'Voisine')
    for jeton, attendu in ((None, 401), (proprietaire, 403), (lecteur, 403)):
        appeler(jeton, liste, attendu)
        appeler(jeton, chemin, attendu, premiere)
    appeler(admin, chemin, 400, {})
    appeler(admin, chemin, 409, {'station_id': voisine['station_id']})
    acces(anciens, True)
    droits = publication(anciens)
    autres = publication(voisins)

    # Deux sources de la Station, une voisine et un rover sur le même point.
    flux = {str(i): {'id': i, 'type': genre, 'mountpoint': mp, 'ip': f'192.0.2.{i}',
                     'received_bytes': 120, 'start': '2026-12-16T01:00:00Z'}
            for i, genre, mp in [(41, 'source', 'DUNE1'), (42, 'source', 'DUNE2'),
                                 (43, 'source', 'EST'), (44, 'client', 'DUNE1')]}
    net = d / 'simulation' / 'net'
    net.write_text(json.dumps(flux))
    verifier(appeler(operateur, chemin, 200, premiere)['ok'] is True, 'Station déliée par l’opérateur')
    lignes = (d / 'faux-caster.journal').read_text().splitlines()
    verifier(sorted(l for l in lignes if l.startswith('POST drop')) == ['POST drop id=41', 'POST drop id=42'],
             'seules les deux sources de la Station sont coupées')
    net.write_text('{}')
    sans_liaison()
    acces(anciens, False)
    verifier(historique() == temoins, 'historique et propriétaires inchangés après retrait')
    acces(voisins, True)
    verifier(publication(voisins) == autres, 'publication voisine inchangée')

    # Un homonyme n’hérite ni du nom ni de son historique.
    homonyme = demander('Autre', ['DUNE1'])
    gestion(f'pairing{homonyme}/accept', {'mountpoints': ['DUNE1'], 'create': True}, 409)
    station('Autre', homonyme + '/withdraw', {})
    tiers = accepter('Autre', demander('Autre', ['DUNE1-2']), ['DUNE1-2'], True)
    acces(tiers, True)
    sans_liaison()
    regles = gestion('pairing/auto')['policy']
    gestion('pairing/auto', dict(regles, enabled=True), methode='PUT')
    # Même sans les noms mémorisés localement, la même Station retrouve les deux bases.
    retour = demander('Polder', ['', ''])
    sql(f"UPDATE pairing_requests SET updated_at=now()-interval '11 minutes' WHERE id='{retour[1:]}'")
    verifier(station('Polder', retour)['state'] == 'pending',
             'le réexamen automatique ne rétablit pas une Station déliée')
    lignes = next(r for r in gestion()['requests'] if r['id'] == retour[1:])['existing_bases']
    verifier([b['mountpoint'] for b in lignes] == noms and
             all(b['linked'] and b['unlinked'] and b['available'] for b in lignes),
             'les deux noms conservés sont proposés pour un accord explicite')
    sans_liaison()
    nouveaux = accepter('Polder', retour, noms, False)
    seconde = liaison()
    verifier(seconde != premiere, 'la nouvelle liaison a son propre identifiant')
    appeler(admin, chemin, 409, premiere)
    acces(anciens, False)
    acces(nouveaux, True)
    droits_neufs = publication(nouveaux)
    verifier(all(a['source_password'] != b['source_password'] and droits[mp] != droits_neufs[mp]
                 for mp, a, b in zip(noms, anciens, nouveaux)), 'publication renouvelée pour les deux noms')
    verifier(historique() == temoins and sql('SELECT count(*) FROM bases') == '4',
             'mêmes bases, mêmes observations, aucune création au retour')

    # Un refus du rechargement doit rester visible malgré le retrait effectif des accès.
    (d / 'simulation' / 'reload.post').write_text('{"result":-1}')
    rep = appeler(admin, chemin, 502, seconde)
    verifier(rep['code'] == 'publication_pending', 'publication restant à vérifier après le retrait par l’administrateur')
    sans_liaison()
    acces(nouveaux, False)
    acces(tiers + voisins, True)
    verifier(historique() == temoins, 'historique intact après le second retrait')
    (d / 'simulation' / 'reload.post').write_text('{"result":0}')
    rep = appeler(admin, 'bases/EST/unlink-station', 200, {'station_id': voisine['station_id']})
    verifier(rep['ok'] is True, 'retrait par l’administrateur après retour du service')
    acces(voisins, False)
    acces(tiers, True)
