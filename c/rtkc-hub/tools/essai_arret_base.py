#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Trois bases, quatre mobiles, un arrêt. Sur 127.0.0.1 uniquement, avec PostgreSQL jetable."""
import json
import secrets
import signal
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from essai_near_bases import (APERCU, KM, LAT, LON, RoverNear, Source, appel, attendre, connexion,
                              ecr, gga, message, preparer, psql, verifier)


def essais(args, st, racine):
    port, ntrip, _, gen, _, sortie, caster, hub = preparer(args, st, racine)
    sources, mobiles = {}, {}

    def releve():
        s = psql(st['pg_port'], "SELECT value::text FROM settings WHERE key='caster:virtual'")
        return json.loads(s) if s else {}

    def abonnements():
        return {r['user']: (r['id'], r['base'], r['switches']) for r in releve().get('rovers', [])}

    def sert(attendu):
        return attendre(lambda: {k: v[1] for k, v in abonnements().items()} == attendu, 35)

    def retrait(mp, valeur):
        code, v = appel(port, 'PATCH', '/api/v1/bases/' + mp, admin, {'near_excluded': valeur})
        verifier(f'{mp} exclusion {valeur}', code == 200 and v.get('caster_reloaded'), message(v))

    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        mdp_lecture = secrets.token_urlsafe(18)
        code, _ = appel(port, 'POST', '/api/v1/users', admin,
                        {'username': 'lecture', 'password': mdp_lecture, 'role': 'viewer'})
        verifier('création du compte en lecture', code in (200, 201))
        lecture = connexion(port, 'lecture', mdp_lecture)
        for mp in ('B1', 'B2', 'B3'):
            code, v = appel(port, 'POST', '/api/v1/bases', admin, {
                'mountpoint': mp, 'identifier': 'Base ' + mp, 'country': 'FRA', 'lat': LAT[mp],
                'lon': LON, 'state': 'active'})
            verifier('création ' + mp, code in (200, 201), message(v))
            attendre(lambda: mp + ':' in (gen / 'source.auth').read_text(), 30)
            sources[mp] = Source(ntrip, mp, v['source_credentials']['password'])
            verifier('source locale ' + mp, 'OK' in sources[mp].reponse)

        code, _ = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserve_all': True})
        verifier('NEAR respecte les listes des comptes', code == 200)
        for nom, montages in [('direct', ['B1']), ('ouvert', ['NEAR', 'B1', 'B2', 'B3']),
                              ('limite', ['NEAR', 'B1']), ('ancien', ['NEAR', 'B1', 'B2'])]:
            mdp = secrets.token_urlsafe(16)
            code, v = appel(port, 'POST', '/api/v1/rover-accounts', admin, {
                'username': nom, 'password': mdp, 'max_sessions': -1, 'mounts': montages})
            verifier('compte ' + nom, code == 201 and v.get('caster_reloaded'))
            mobiles[nom] = RoverNear(ntrip, None if nom == 'direct' else 2, montages[0], nom, mdp)
            verifier('connexion ' + nom, mobiles[nom].statut == '200')

        tous = {'ouvert': 'B1', 'limite': 'B1', 'ancien': 'B1'}
        verifier('trois NEAR sur B1', sert(tous), str(abonnements()))
        # La relève recalcule le choix, sans rajeunir la position du mobile.
        mobiles['ancien'].km = None
        time.sleep(32)
        retrait('B1', True)
        verifier('le mobile sans nouvelle GGA a rejoint B2', sert({'ouvert': 'B2', 'limite': None, 'ancien': 'B2'}))
        retrait('B1', False)
        retrait('B2', True)
        verifier('retour du mobile sur B1 sans nouvelle GGA', sert(tous))
        retrait('B2', False)
        verifier('trois candidates', attendre(lambda: sum(b['near_candidate'] for b in releve().get('bases', [])) == 3, 35))
        verifier('NEAR demandé et B1 servie', [(r['mountpoint'], r['base']) for r in releve()['rovers']] == [('NEAR', 'B1')] * 3)
        avant = abonnements()
        table = (gen / 'sourcetable.dat').read_bytes()
        demande = {'single': True, 'mountpoints': ['B1'], 'near_excluded': True, 'maintenance': True}
        verifier('aperçu de maintenance interdit en lecture simple', appel(port, 'POST', APERCU, lecture, demande)[0] == 403)
        for mauvaise in ({'single': False}, {'near_excluded': False}, {'mountpoints': ['B1', 'B2']}):
            verifier('simulation ambiguë refusée', appel(port, 'POST', APERCU, admin, demande | mauvaise)[0] == 400)
        code, v = appel(port, 'POST', APERCU, admin, demande)
        verifier('direct, repli, sans solution et position ancienne', code == 200 and v.get('state') == 'ok' and
                 [v[k] for k in ('direct', 'fallback', 'without_base', 'unknown')] == [1, 1, 1, 1], message(v))
        verifier('de 2 à 18 km, soit 16 km de plus', v.get('max_extra_km') == 16 and v.get('longest_km') == 18)
        verifier('calcul et relevé datés', v.get('at') and v.get('calculated_at') and v.get('position_max_age_s') == 30)
        verifier('aucune identité ni coordonnée', not any(k in json.dumps(v) for k in ('ouvert', 'limite', 'ancien',
                                                                                       '"lat"', '"lon"', '"user"', '"id"')))
        date = releve().get('at')
        verifier('mêmes abonnements après un nouveau relevé', attendre(lambda: releve().get('at') != date, 20)
                 and avant == abonnements() and table == (gen / 'sourcetable.dat').read_bytes()
                 and all(r.vivant and not r.muet() for r in mobiles.values()))

        # /net fournit encore des coordonnées pour une GGA de qualité zéro.
        sans_fix = gga(45.0 + 2 * KM)[1:].split(b'*')[0].replace(b',E,1,', b',E,0,')
        somme = 0
        for octet in sans_fix:
            somme ^= octet
        date = releve().get('at')
        mobiles['ancien'].s.sendall(b'$' + sans_fix + f'*{somme:02X}\r\n'.encode())
        verifier('nouveau relevé après la GGA sans solution', attendre(lambda: releve().get('at') != date, 20))
        code, v = appel(port, 'POST', APERCU, admin, demande)
        verifier('la GGA récente de qualité zéro reste indéterminée',
                 code == 200 and v.get('unknown') == 1 and v.get('fallback') == 1, message(v))

        # Simuler un départ et une arrivée entre /virtual et /net en remplaçant
        # le numéro d'une session dans le relevé. Seule la nouvelle compte.
        for _ in range(3):
            psql(st['pg_port'], """UPDATE settings SET value=jsonb_set(value,'{rovers}',
                (SELECT jsonb_agg(CASE WHEN r->>'user'='ouvert' THEN jsonb_set(r,'{id}','9999999') ELSE r END)
                 FROM jsonb_array_elements(value->'rovers') r)) WHERE key='caster:virtual'""")
            code, v = appel(port, 'POST', APERCU, admin, demande)
            if v.get('unknown') == 2:
                break
        verifier('seuls les abonnements en cours comptent, sans repli supposé pour le nouveau',
                 code == 200 and [v[k] for k in ('direct', 'fallback', 'without_base', 'unknown')] == [1, 0, 1, 2]
                 and v['max_extra_km'] is None, message(v))
        date = releve().get('at')
        verifier('relevé suivant reçu', attendre(lambda: releve().get('at') != date, 20))

        for cause, modification in [('stale', "updated_at=now()-interval '1 hour'"),
                                    ('truncated', "value=jsonb_set(value,'{truncated}','true')")]:
            # Le collecteur peut remplacer le relevé entre les deux appels.
            for _ in range(3):
                psql(st['pg_port'], "UPDATE settings SET " + modification + " WHERE key='caster:virtual'")
                code, v = appel(port, 'POST', APERCU, admin, demande)
                if v.get('cause') == cause:
                    break
            verifier('relevé ' + cause + ' : directs encore connus et aucun faux zéro',
                     code == 200 and v.get('cause') == cause and v['state'] == 'unknown'
                     and v['direct'] == 1 and v['unknown'] == 3 and v['fallback'] is None
                     and v['without_base'] is None and v['max_extra_km'] is None and v['beyond_alert'] is None, message(v))
            date = releve().get('at')
            verifier('relevé suivant reçu', attendre(lambda: releve().get('at') != date, 20))

        sources['B1'].fermer()
        verifier('arrêt réel : B2 pour le compte autorisé, aucune base pour le compte limité',
                 sert({'ouvert': 'B2', 'limite': None, 'ancien': 'B2'}), str(abonnements()))
        verifier('arrêt réel : le direct perd la source, le repli reçoit le flux', attendre(
            lambda: mobiles['direct'].muet() and not mobiles['ouvert'].muet() and mobiles['limite'].muet(), 15))
    finally:
        for r in [*mobiles.values(), *sources.values()]:
            r.fermer()
        hub.arreter()
        if caster.poll() is None:
            caster.send_signal(signal.SIGTERM)
            try:
                caster.wait(timeout=20)
            except subprocess.TimeoutExpired:
                caster.kill()
        sortie.close()
    log = (racine / 'c-near.log').read_text(errors='replace')
    verifier('aucun rapport des assainisseurs', not any(k in log for k in ('ERROR: AddressSanitizer', 'runtime error', 'LeakSanitizer')))


if __name__ == '__main__':
    ecr.essais = essais
    ecr.main()
