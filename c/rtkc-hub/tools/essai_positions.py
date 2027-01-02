#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Position des bases sur une base jetable."""
import argparse
import os
from pathlib import Path
import re
import secrets
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402


def verifier(ok, titre):
    print(('ok    ' if ok else 'ÉCHEC ') + titre)
    if not ok:
        raise AssertionError(titre)


def exercice(binaire, racine, mode):
    base = os.environ['MH_PUB_DB_URL']
    db = 'positions_' + mode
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
        appel('GET', 'positions', 401)
        for nom, role in [('essai-op', 'operator'), ('essai-lecture', 'viewer'), ('essai-base', 'owner')]:
            appel('POST', 'users', 200, {'username': nom, 'password': mdp, 'role': role}, admin)
        appel('GET', 'positions', 403, jeton=connexion('essai-base'))
        agent = appel('POST', 'agents', 200, {'name': 'positions'}, admin)
        appel('GET', 'positions', 403, jeton=agent['token'])
        op, lecteur = connexion('essai-op'), connexion('essai-lecture')
        for token in (admin, op, lecteur):
            doc = appel('GET', 'positions', 200, jeton=token)
            verifier(doc['totals']['all'] == 0 and doc['points'] == [] and not doc['items'], 'réseau vide')
        for q in ['state=bad', 'q=', 'q='+'x'*101, 'offset=-1', 'offset=100001', 'points=2',
                  'points=-1', 'limit=0', 'limit=201', 'autre=2']:
            appel('GET', 'positions?'+q, 400, jeton=lecteur)
        socle.psql(base, db, """
          INSERT INTO bases(mountpoint,origin,state,country) VALUES ('TEST_A','local','active','FRA'),('TESTAB','local','active','FRA');
        """)
        doc = appel('GET', 'positions?q=test%5F&points=0', 200, jeton=lecteur)
        verifier(doc['items_total'] == 1 and doc['totals']['unchecked'] == 2, 'filtre littéral et totaux globaux')
        verifier(doc['items'][0]['mountpoint'] == 'TEST_A', 'ordre de lecture')
        verifier(doc['items'][0]['horizontal_m'] is None, 'inconnue sans mesure')
        # Même instantané logique, douze pages disjointes. Un seul appel chronométré.
        socle.psql(base, db, """
          UPDATE watch_config SET auto_degrade = true WHERE id=1;
          DELETE FROM base_rules WHERE code='deplacee';
          INSERT INTO bases(mountpoint,origin,state,country,rtk_enabled,ppp_enabled)
            SELECT 'P' || lpad(i::text,4,'0'), 'local','active','FRA',false,false
              FROM generate_series(1,2398) AS i;
        """)
        debut = time.perf_counter_ns()
        doc = appel('GET', 'positions?limit=200', 200, jeton=lecteur)
        ms = (time.perf_counter_ns()-debut)/1_000_000
        print(f'Lecture de 2 400 bases, première page et cible en {ms:.1f} ms')
        verifier(doc['watch']['demote_on_move'] is False, 'règle absente, pas de dégradation automatique')
        attendues = [f'P{i:04}' for i in range(1,2399)] + ['TESTAB', 'TEST_A']
        vues = []
        for offset in range(0,2400,200):
            if offset:
                doc = appel('GET', f'positions?limit=200&points=0&offset={offset}', 200, jeton=lecteur)
                verifier(not doc['points'], 'aucun point redemandé')
            n = doc['totals']
            verifier(sum(n[k] for k in ('moved','stopped','pending','in_place','unchecked')) ==
                     n['all'] == doc['items_total'] == 2400, 'cinq états exhaustifs')
            verifier(doc['offset'] == offset and len(doc['items']) == doc['limit'] == 200, 'page complète')
            vues.extend(b['mountpoint'] for b in doc['items'])
        verifier(sorted(vues) == attendues, '2 400 bases sans trou ni doublon')
        verifier(ms < 300, 'lecture initiale en moins de 300 ms')
        socle.psql(base, db, """
          INSERT INTO base_rtk_state(mountpoint,status,at,fixed,de,dn,sigma_u) VALUES
            ('P0001','fixed',now(),true,0.06,0.08,0.009),
            ('P0002','fixed',now()-interval '10 minutes',true,0.04,0.03,0.02);
          INSERT INTO base_ppp_state(mountpoint,status,at,fixed,de,dn,sigma_e,sigma_n) VALUES
            ('P0001','fixed',now(),true,0.03,0.04,0.003,0.004),
            ('P0002','float',now(),false,0,0,null,null);
        """)
        lignes = {b['mountpoint']: b for b in appel('GET', 'positions?q=P000&limit=200', 200, jeton=lecteur)['items']}
        premiere, autre = lignes['P0001'], lignes['P0002']
        verifier(abs(premiere['ppp_horizontal_m']-0.05)<1e-10 and abs(premiere['rtk_horizontal_m']-0.1)<1e-10,
                 'deux mesures fixées récentes, écarts distincts')
        verifier(abs(premiere['ppp_sigma_h']-0.005)<1e-10 and premiere['rtk_sigma_u']==0.009,
                 'précision à plat PPP et précision en hauteur RTK')
        verifier(autre['ppp_horizontal_m'] is None and autre['rtk_horizontal_m'] is None,
                 'ni une mesure flottante ni une mesure ancienne ne confirment un déplacement')
        # Aucune voisine : seulement des bases sur le même site, ou vraiment personne à portée.
        detail = re.search(r'MH_RTK_SAME_SITE "([^"]+)"', (Path(__file__).resolve().parents[1] / 'src/rtk.h').read_text()).group(1)
        socle.psql(base, db, f"""
          UPDATE watch_config SET enabled=true WHERE id=1;
          UPDATE bases SET rtk_enabled=true, ref_x=4627851, ref_y=119640, ref_z=4372993 WHERE mountpoint IN ('P0003','P0004');
          INSERT INTO base_watch(mountpoint,verdict,updated_at) VALUES ('P0003','ok',now()),('P0004','ok',now())
            ON CONFLICT (mountpoint) DO UPDATE SET verdict='ok', updated_at=now();
          INSERT INTO base_rtk_state(mountpoint,status,detail) VALUES
            ('P0003','no_reference','{detail}'),('P0004','no_reference','aucune base voisine');
        """)
        lignes = {b['mountpoint']: b for b in appel('GET', 'positions?q=P000&limit=200', 200, jeton=lecteur)['items']}
        verifier([lignes[m]['reason'] for m in ('P0003', 'P0004')] == ['same_site', 'no_neighbour'],
                 f'même site distingué de « aucune voisine » ({lignes["P0003"]["reason"]}, {lignes["P0004"]["reason"]})')
        socle.psql(base, db, "UPDATE bases SET rtk_enabled=false WHERE mountpoint IN ('P0003','P0004')")
        # La référence et sa génération ne bougent pas durant la confirmation,
        # mais la moyenne PPP peut être remplacée par une nouvelle solution.
        socle.psql(base, db, """
          UPDATE bases SET ppp_enabled=true, lat=43.6, lon=1.48, ref_source='declared',
            ref_frame='ETRF2000', ref_point='arp', ref_x=4627851, ref_y=119640, ref_z=4372993
            WHERE mountpoint='P0001';
          UPDATE base_ppp_state SET mean_x=4627851.1, mean_y=119639.95, mean_z=4372993.08,
            mean_n=1240, at=now(), fixed=true, status='fixed' WHERE mountpoint='P0001';
          INSERT INTO base_ppp_mean_settings SELECT 'P0001', ppp_mean_settings('P0001')
            ON CONFLICT (mountpoint) DO UPDATE SET settings = EXCLUDED.settings;
        """)
        route = 'ppp/bases/P0001'
        def position():
            return socle.psql(base, db, "SELECT ref_x,ref_y,ref_z,ref_source, "
                              "(SELECT count(*) FROM base_reference_adoptions WHERE mountpoint='P0001'), "
                              "(SELECT count(*) FROM base_positions WHERE mountpoint='P0001') "
                              "FROM bases WHERE mountpoint='P0001'")
        avant = position()
        generation = appel('GET', route+'/adoption', 200, jeton=op)['generation']
        choix = appel('GET', route, 200, jeton=op)
        adoption = route+'/adopt?expected_generation='+str(generation)
        triplet = ''.join(f'&expected_{a}='+str(choix['mean_'+a]) for a in 'xyz')
        # Sans le triplet (ancienne page, script), les gardes de la solution valent aussi.
        for champ, valeur, demandes in [
                ('mean_x', 'mean_x+0.006', [triplet]), ('mean_y', 'mean_y-0.006', [triplet]),
                ('mean_z', 'mean_z+0.006', [triplet]),
                ('fixed', 'false', [triplet, '']), ('status', "'down'", [triplet, '']),
                ('at', "now()-interval '10 minutes'", [triplet, ''])]:
            socle.psql(base, db, f"UPDATE base_ppp_state SET {champ}={valeur} WHERE mountpoint='P0001'")
            for demande in demandes:
                appel('POST', adoption+demande, 409, jeton=op)
                verifier(position() == avant, f"{champ} modifié entre affichage et adoption, "
                         f"{'avec' if demande else 'sans'} la moyenne affichée, référence et historiques intacts")
            socle.psql(base, db, "UPDATE base_ppp_state SET mean_x=4627851.1, mean_y=119639.95, mean_z=4372993.08, "
                                "at=now(), status='fixed', fixed=true WHERE mountpoint='P0001'")
        appel('POST', adoption+'&expected_x=4627851.1', 400, jeton=op)
        verifier(position() == avant, 'aucune écriture avec une moyenne incomplète')
        # Le calcul en marche déplace un peu sa moyenne toutes les quelques secondes : 0,01 mm n'est pas un refus.
        socle.psql(base, db, "UPDATE base_ppp_state SET mean_x=mean_x+0.00001, mean_n=mean_n+1 WHERE mountpoint='P0001'")
        en_base = appel('GET', route, 200, jeton=op)
        verifier(en_base['mean_x'] != choix['mean_x'], 'la moyenne a bougé depuis son affichage')
        retour = appel('POST', adoption+triplet, 200, jeton=op)
        verifier(retour['adopted'] and retour['ecef'] == [en_base['mean_'+a] for a in 'xyz'] and
                 list(map(float, position().split('|')[:3])) == retour['ecef'], 'la moyenne en vigueur est écrite, à 0,01 mm de celle confirmée')
        # Voie des voisines : l'écart affiché est comparé à celui qui serait écrit.
        socle.psql(base, db, """
          INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs,
            component_size, identifiable) VALUES ('P0001', now(), 'moved', 0.10, 0.098, 0.01, 4627851.3, 119640.1, 4372993.1,
            1, 3, 30, 4, true)""")
        avant = position()
        montre = {'mountpoints': ['P0001'], 'expected_de': 0.10, 'expected_dn': 0.098, 'expected_du': 0.01}
        for champ in ('de', 'dn', 'du'):
            socle.psql(base, db, f"UPDATE base_network SET {champ}={champ}+0.006 WHERE mountpoint='P0001'")
            refus = appel('POST', 'network/adopt', 409, montre, jeton=op)
            verifier(position() == avant and 'écart' in refus['error'], f'voisines, {champ} changé depuis l’affichage, rien d’écrit')
            socle.psql(base, db, f"UPDATE base_network SET {champ}={champ}-0.006 WHERE mountpoint='P0001'")
        for mauvais in [{k: v for k, v in montre.items() if k != 'expected_dn'},
                        {k: v for k, v in montre.items() if k != 'mountpoints'},
                        dict(montre, mountpoints=['P0001', 'P0002'])]:
            appel('POST', 'network/adopt', 400, mauvais, jeton=op)
        socle.psql(base, db, "UPDATE base_network SET updated_at=now()-interval '11 minutes' WHERE mountpoint='P0001'")
        vide = appel('POST', 'network/adopt', 200, montre, jeton=op)
        verifier(vide['adopted'] == 0 and position() == avant, 'voisines, mesure trop vieille, rien d’écrit et le hub le dit')
        socle.psql(base, db, "UPDATE base_network SET updated_at=now(), de=de+0.00001 WHERE mountpoint='P0001'")
        fait = appel('POST', 'network/adopt', 200, montre, jeton=op)
        verifier(fait['adopted'] == 1 and fait['mountpoints'] == ['P0001'] and position() != avant,
                 'voisines, écart confirmé à 0,01 mm près, position écrite')
    finally:
        rc = h.arreter()
        verifier(rc == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du Hub')
        verifier(not socle.ECHECS, 'assainisseurs')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as dossier:
        exercice(Path(args.c).resolve(), Path(dossier), '0')
