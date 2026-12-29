#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle des ajouts propres au C déclarés dans banc/ecarts_c.json (banc.py, ecart_c_champs).

Sans hub ni base de données. Vérifie que la mise de côté est étroite :
  - le champ déclaré n'est retiré que sur la bonne méthode, le bon chemin et la valeur déclarée ;
  - une autre valeur (caster_reloaded false), une autre route ou un autre champ restent comparés ;
  - les tables déclarées s'ajoutent aux écarts voulus de regles.json sans les remplacer ;
  - chaque entrée du fichier porte sa raison et son commit ;
  - une réponse entière (blocage ou levée quand le caster ne se recharge pas) n'est mise de côté
    que dans le scénario déclaré, si le Rust rend 502 caster_unavailable ET le C 200 avec
    caster_pending true ; toute autre paire reste comparée ;
  - le journal de modération : seules les entrées du C notées en base comme mises de côté sont
    retirées des lectures, les numéros suivants ramenés d'autant ; ailleurs, rien ne change ;
  - le score d'une base muette (« scores ») : les clés ajoutées par le C sont retirées et le score
    mis de côté reprend sa place, dans le corps et dans le texte comparé octet pour octet, sur les
    routes déclarées seulement ; un objet sans la marque, une autre route ou une autre méthode ne
    changent pas ; un texte qui ne se corrige pas est retiré (l'écart le dira) ; les mêmes ajouts
    sont retirés du contexte envoyé au fournisseur d'IA (« contexte_ia »), le reste y reste comparé ;
  - après le gel de la référence : l'empreinte d'une migration changée n'est reprise que si elle
    vaut exactement celle déclarée (« empreintes_migrations »), les colonnes retirées par le C sont
    remises à null (« colonnes_retirees ») et une valeur non nulle de la référence reste un écart ;
  - un élément propre au C dans une liste (« elements ») et une valeur voulue autre (« valeurs »)
    ne sont mis de côté que sur la route, la requête et les valeurs déclarées.

    python3 -I banc/essai_ecarts_c.py        (aussi : make banc-controle)
"""
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402

CRED = {'methode': 'POST', 'chemin': '/api/v1/bases/MIEN1/credentials'}


def rep(**corps):
    return {'statut': 200, 'entetes': {}, 'corps': dict(corps)}

# Déclencheur posé dans la base du C : chaque moyenne PPP reçoit les réglages de sa base, comme les note
# le service PPP du C (le hub refuse d'adopter une moyenne sans réglages).
NEAR_ANTENNES = ("CREATE FUNCTION banc_near_antennes() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN PERFORM "
                 "setval(pg_get_serial_sequence('alerts', 'id'), NEW.id, false); RETURN NULL; END $$; "
                 "CREATE TRIGGER banc_near_antennes BEFORE INSERT ON alerts FOR EACH ROW "
                 "WHEN (NEW.key = 'near:antennes') EXECUTE FUNCTION banc_near_antennes()")
MOYENNE_NOTEE = (
    'CREATE FUNCTION banc_reglages_moyenne() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN '
    'INSERT INTO base_ppp_mean_settings (mountpoint, settings) SELECT NEW.mountpoint, ppp_mean_settings(NEW.mountpoint) '
    'WHERE ppp_mean_settings(NEW.mountpoint) IS NOT NULL ON CONFLICT (mountpoint) DO UPDATE SET settings = EXCLUDED.settings; '
    'RETURN NULL; END $$; CREATE TRIGGER banc_reglages_moyenne AFTER INSERT OR UPDATE ON base_ppp_state '
    'FOR EACH ROW EXECUTE FUNCTION banc_reglages_moyenne()')


class EcartsC(unittest.TestCase):
    def setUp(self):
        self.rg = banc.regles()

    def test_champ_retire_seulement_si_declare(self):
        r = rep(mountpoint='MIEN1', password='<password>', caster_reloaded=True)
        self.assertEqual(len(banc.ecart_c_champs(r, CRED, self.rg)), 1)
        self.assertEqual(r['corps'], {'mountpoint': 'MIEN1', 'password': '<password>'})

    def test_valeur_false_gardee(self):
        r = rep(mountpoint='MIEN1', caster_reloaded=False, warning='caster pas encore à jour')
        self.assertEqual(banc.ecart_c_champs(r, CRED, self.rg), [])
        self.assertIn('caster_reloaded', r['corps'])

    def test_autre_route_ou_methode(self):
        for req in ({'methode': 'GET', 'chemin': CRED['chemin']},
                    {'methode': 'POST', 'chemin': '/api/v1/bases/MIEN1'},
                    {'methode': 'POST', 'chemin': '/api/v1/bases/MIEN1/credentials/x'}):
            r = rep(caster_reloaded=True)
            self.assertEqual(banc.ecart_c_champs(r, req, self.rg), [], req)
            self.assertIn('caster_reloaded', r['corps'])

    def test_autre_champ_garde(self):
        r = rep(caster_reloaded=True, caster_error='x')
        banc.ecart_c_champs(r, CRED, self.rg)
        self.assertEqual(r['corps'], {'caster_error': 'x'})

    def test_texte_compact(self):
        bloc = {'methode': 'POST', 'chemin': '/api/v1/moderation/blocks'}
        r = rep(caster_pending=False, id=4)
        r['texte'] = '{"caster_pending":false,"dropped_sessions":[],"id":4}'
        banc.ecart_c_champs(r, bloc, self.rg)
        self.assertEqual(r['texte'], '{"dropped_sessions":[],"id":4}')
        r = rep(caster_pending=False)
        r['texte'] = '{ "caster_pending" : false }'  # autre forme : texte retiré, l'écart le dira
        banc.ecart_c_champs(r, bloc, self.rg)
        self.assertNotIn('texte', r)
        r = rep(caster_pending=True, id=9)
        self.assertEqual(banc.ecart_c_champs(r, bloc, self.rg), [])

    def test_corps_non_objet(self):
        r = {'statut': 200, 'entetes': {}, 'corps': [{'caster_reloaded': True}]}
        self.assertEqual(banc.ecart_c_champs(r, CRED, self.rg), [])

    def test_tables_ajoutees_aux_ecarts_voulus(self):
        brut = json.loads(banc.REGLES.read_text())
        for t, cond in brut.get('ecarts_voulus', {}).items():
            self.assertIn(cond, self.rg['ecarts_voulus'][t])
        self.assertIn("caster:dernier_rechargement", self.rg['ecarts_voulus']['settings'])

    def test_sequences_decipede(self):
        for a, b in [(2, 1), (3, 0), (3, True), (4, 1), (3, 2)]:
            with self.assertRaises(ValueError):
                banc.sequences_decipede([dict(mountpoint='DEC1', event_seq=a), dict(mountpoint='DEC2', event_seq=b)])
        lignes = [dict(mountpoint=k, event_seq=n) for k, n in [('DEC1',3),('DEC2',1),('DEC3',4)]]
        banc.sequences_decipede(lignes)
        self.assertEqual([r['event_seq'] for r in lignes], [0, 0, 4])
        actifs = banc.ecarts_c_du_scenario(banc.regles(), 'decipede_firmware')['ecarts_c_journaux']
        self.assertEqual({k:v['nombre'] for k,v in actifs.items()}, {'station_events':4, 'alerts':3, 'telemetry':1})

    def test_decipede_avant_et_apres(self):
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'decipede_firmware')
        self.assertEqual(banc.avant_requetes(rg)['ecarts_c_journaux'], {})
        self.assertEqual(set(rg['ecarts_c_journaux']), {'station_events', 'alerts', 'telemetry'})
        for a, b in ((0, 0), (3, 0), (2, 1), (4, 1), (True, 1)):
            with self.assertRaises(ValueError):
                banc.sequences_decipede([dict(mountpoint='DEC1', event_seq=a), dict(mountpoint='DEC2', event_seq=b)])

    def test_fin_recu_exacte(self):
        e = banc.regles()['ecart_fin_recu']
        self.assertEqual(e['scenarios'], ['stations_enrolement'])
        self.assertTrue(e['raison'] and e['decision'] and e['commit'])

        def base(etat, **modifier):
            ligne = dict(id='I6', station_id='st-6', state=etat, receipt_token=None, receipt_until='date')
            return {'station_invitations': [json.dumps({**ligne, **modifier}, sort_keys=True)]}

        ref, c = base('expired'), base('claimed')
        def comparer(a, b, nom='stations_enrolement', regle=e):
            ajuste, erreurs = banc.comparer_fin_recu(regle, nom, a, b)
            return erreurs + banc.comparer_bases(ajuste, b)

        self.assertEqual(comparer(ref, c), [])
        self.assertTrue(comparer(ref, c, 'invitations_creation'))
        self.assertTrue(comparer(ref, c, regle={}))
        self.assertTrue(comparer(ref, ref))
        self.assertTrue(comparer(c, c))
        self.assertTrue(comparer({}, {}))
        for change in (dict(receipt_token='encore présent'), dict(receipt_until=None),
                       dict(station_id='autre'), dict(id='I7'), dict(autre=True)):
            self.assertTrue(comparer(ref, base('claimed', **change)))
            self.assertTrue(comparer(base('expired', **change), c))

    def test_entrees_documentees(self):
        ec = json.loads(banc.ECARTS_C.read_text())
        tables = [x for v in ec['tables'].values() for x in (v if isinstance(v, list) else [v])]
        for e in tables + ec['champs'] + ec['reponses'] + banc.entrees_journaux_c(ec['journaux']):
            self.assertTrue(e.get('raison') and e.get('commit'), e)
        duree = ec['duree_surveillance']
        for cle in ('raison', 'commit', 'decision'):
            self.assertIsInstance(duree.get(cle), str)
            self.assertTrue(duree[cle].strip(), cle)
        self.assertEqual(duree['scenarios'], ['surveillance_vbs'])
        for e in ec.get('requetes', []):
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('scenarios') and e.get('requetes'), e)
        for e in ec.get('sql_avant_c', []):
            self.assertTrue(e.get('sql') and e.get('raison') and e.get('decision') and e.get('commit'), e)
        for e in ec.get('corps_c', []):
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('scenarios') and e.get('requetes')
                            and isinstance(e.get('json'), dict) and e['json'], e)
        for e in ec.get('scores', []):
            self.assertTrue(e.get('raison') and e.get('commit') and e.get('chemins') and e.get('ajoutees'), e)
        for k in ('empreintes_migrations', 'colonnes_retirees', 'contexte_ia', 'elements', 'valeurs'):
            self.assertTrue(ec.get(k), k)
            for e in ec[k]:
                self.assertTrue(e.get('raison') and e.get('commit'), e)

    def test_sql_avant_c_pour_le_c_seulement(self):
        # Réglage propre au C posé dans la base du C seulement ; jamais pour le Rust (témoin, gel).
        sql = [e['sql'] for e in self.rg['ecarts_c_sql_avant']]
        self.assertTrue(sql)
        self.assertEqual(banc.ecart_c_sql_avant(self.rg, 'c'), sql)
        self.assertEqual(banc.ecart_c_sql_avant(self.rg, 'rust'), [])
        self.assertEqual(banc.ecart_c_sql_avant(None, 'c'), [])
        self.assertEqual(banc.ecart_c_sql_avant({}, 'c'), [])

    def test_regle_muette_coupee_et_declaree(self):
        # Éteintes par défaut : « deplacee » allumée (comportement du Rust) et « muette » éteinte
        # explicitement, et rien d'autre ; les lignes posées sont déclarées dans « tables »,
        # étroitement : une autre règle, ou une règle réglée par un compte, resterait un écart.
        self.assertEqual(banc.ecart_c_sql_avant(self.rg, 'c'),
                         ["INSERT INTO base_rules (code, enabled) VALUES ('deplacee', true)",
                          "INSERT INTO base_rules (code, enabled) VALUES ('muette', false)",
                          "INSERT INTO settings (key, value) VALUES ('ppp:adoption_min_n', '{\"min_n\": 1}')",
                          "INSERT INTO settings (key, value) VALUES ('bases:table_sources', '{\"relayees\": true, \"fermer_alertes\": false}')",
                          MOYENNE_NOTEE, NEAR_ANTENNES])
        cond = self.rg['ecarts_voulus']['base_rules']
        self.assertEqual(cond, "code IN ('muette', 'deplacee') AND updated_by IS NULL")
        # Minimum du serveur de l'adoption PPP (propre au C) : sa seule clé est déclarée dans settings.
        self.assertIn("key = 'ppp:adoption_min_n'", self.rg['ecarts_voulus']['settings'])
        # Réglages notés avec chaque moyenne PPP posée par un scénario (table propre au C).
        self.assertEqual(self.rg['ecarts_voulus']['base_ppp_mean_settings'], 'true')
        # Entrées relayées d'un caster amont (propre au C, éteintes par défaut) rallumées et fermeture
        # des alertes des bases archivées (propre au C, allumée par défaut) éteinte pour le banc ;
        # seule leur clé est déclarée dans settings.
        self.assertIn("key = 'bases:table_sources'", self.rg['ecarts_voulus']['settings'])

    def test_lignes_rust_limitees_au_scenario(self):
        # Lignes du Rust que le C efface, voulu : documentées, rangées par scénario, jamais ailleurs.
        ec = json.loads(banc.ECARTS_C.read_text())
        for e in ec.get('lignes_rust', []):
            self.assertTrue(e.get('table') and e.get('scenarios') and e.get('egal') and e.get('raison')
                            and e.get('decision') and e.get('commit'), e)
        rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'fond_purge_invalide')
        self.assertEqual([e['table'] for e in rg['ecarts_c_lignes_rust']], ['gga_points'])
        for autre in ('fond_purge', 'rovers', 'caster'):
            rg2 = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), autre)
            self.assertEqual(rg2['ecarts_c_lignes_rust'], [], autre)
        # Seules les lignes égales sur toutes les colonnes déclarées sont retirées, de la seule table nommée.
        l = lambda **x: json.dumps(x, sort_keys=True)  # noqa: E731
        base = {'gga_points': [l(session_id=9004, lat=45.1, lon=4.5, mountpoint='P1', id=3),
                               l(session_id=9005, lat=45.1, lon=4.5, mountpoint='P1', id=4)],
                'sessions': [l(session_id=9004, lat=45.1, lon=4.5, mountpoint='P1')]}
        out = banc.ecart_c_lignes_rust(rg, base)
        self.assertEqual(len(out['gga_points']), 1)
        self.assertIn('9005', out['gga_points'][0])
        self.assertEqual(out['sessions'], base['sessions'])
        self.assertEqual(banc.ecart_c_lignes_rust({}, base), base)

    def test_constat_sans_observation(self):
        # Le constat du flux sans observation disparaît du relevé attendu, avec son évènement et son compteur.
        rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'series')
        l = lambda **x: json.dumps(x, sort_keys=True)  # noqa: E731
        data = {'code': 'antenna_generic', 'present': True, 'severity': 'info'}

        def releve(code='antenna_generic', seq=1):
            return {'station_advice_state': [l(mountpoint=m, codes={code: 'info'}) for m in ('LYON1', 'PROX3')],
                    'station_events': [l(mountpoint=m, seq=1, type='advice_changed', data=dict(data, code=code))
                                       for m in ('LYON1', 'PROX3')],
                    'station_state': [l(mountpoint='LYON1', event_seq=1), l(mountpoint='PROX3', event_seq=seq)]}
        rust = releve()
        c = {'station_advice_state': rust['station_advice_state'][:1], 'station_events': rust['station_events'][:1],
             'station_state': sorted([rust['station_state'][0], l(mountpoint='PROX3', event_seq=0)])}
        self.assertEqual(banc.comparer_bases(banc.ecart_c_lignes_rust(rg, rust), c), [])
        self.assertEqual(rust, releve())
        # Un C qui écrirait encore le constat, un autre constat ou un autre compteur restent des écarts.
        self.assertTrue(banc.comparer_bases(banc.ecart_c_lignes_rust(rg, rust), rust))
        for autre in (releve(code='autre'), releve(seq=2)):
            self.assertEqual(banc.ecart_c_lignes_rust(rg, autre)['station_state'], autre['station_state'])
            self.assertTrue(banc.comparer_bases(banc.ecart_c_lignes_rust(rg, autre), c))
        self.assertEqual(banc.ecarts_c_du_scenario(rg, 'rovers')['ecarts_c_lignes_rust'], [])

    def test_fichiers_caster_verifies(self):
        rg = {'ecarts_c_fichiers_caster': json.loads(banc.ECARTS_C.read_text(encoding='utf-8'))['fichiers_caster']}
        self.assertTrue(all(e.get('raison') and e.get('commit') for e in rg['ecarts_c_fichiers_caster']))
        eph = 'STR;EPH;Ephemerides du reseau (Hub de RTK Community);RTCM 3.3;1019(30);0;GPS;H;FRA;46.0;2.0;0;0;H;none;B;N;;'
        base = 'STR;AAAA;Base;RTCM 3.3;;2;GPS;H;FRA;46.0;2.0;0;0;H;none;B;N;;'
        rust = {'sourcetable.dat': f'{base}\n{eph}\n', 'source.auth': eph}
        self.assertEqual(banc.ecart_c_fichiers_caster(rg, rust),
                         {'sourcetable.dat': f'{base}\n{eph}no-near\n', 'source.auth': eph})
        vide = {'sourcetable.dat': None}
        self.assertEqual(banc.ecart_c_fichiers_caster(rg, vide), vide)

    def test_textes_rust_verifies(self):
        rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'moteur_surveillance')
        self.assertEqual([e['table'] for e in rg['ecarts_c_textes_rust']], ['alerts', 'station_events'])
        self.assertTrue(all(e.get('raison') and e.get('commit') for e in rg['ecarts_c_textes_rust']))
        ligne = lambda qui, e='+0.000': json.dumps(  # noqa: E731
            {'message': f'référence alignée sur le réseau par {qui} : E {e}'}, sort_keys=True, ensure_ascii=False)
        rust = {t: [ligne('operateur')] for t in ('alerts', 'station_events')}
        attendu, fautes = banc.ecart_c_textes_rust(rg, rust)
        self.assertEqual(fautes, [])
        bon = {t: [ligne('le compte n° 4')] for t in rust}
        self.assertEqual(banc.comparer_bases(attendu, bon), [])
        for faux in (rust, {t: [ligne('le compte n° 5')] for t in rust}, {t: [ligne('le compte n° 4', '+0.001')] for t in rust}):
            self.assertTrue(banc.comparer_bases(attendu, faux))
        self.assertEqual(len(banc.ecart_c_textes_rust(rg, bon)[1]), 2)
        self.assertEqual(banc.ecarts_c_du_scenario(rg, 'rovers')['ecarts_c_textes_rust'], [])

    def test_date_ppk(self):
        rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'rovers_ppk')
        self.assertTrue(all(e.get('raison') and e.get('commit') for e in rg['ecarts_c_date_ppk']))
        req = {'chemin': '/api/v1/rover/ppk/${p1}'}
        date = lambda s='journal', t='2026-12-17T17:30:00.000Z': {'source': s, 'start_utc': t}  # noqa: E731
        def rep(d, err=None):
            c = {'error': err, 'summary': {'baseline_km': 1.5, 'date': d, 'first_unix': 1797528600.0} if d else None}
            return {'statut': 200, 'corps': c, 'texte': json.dumps(c, separators=(',', ':'), ensure_ascii=False)}
        r = rep(date())
        self.assertEqual(banc.ecart_c_date_ppk_base(rg, {'ppk_jobs': []})[1].__len__(), 1)  # jamais vue : écart
        self.assertEqual(len(banc.ecart_c_date_ppk(r, req, rg)), 1)
        self.assertEqual(r['corps']['summary'], {'baseline_km': 1.5, 'first_unix': 1797528600.0})
        self.assertNotIn('date', r['texte'])
        for d in (date('supposée'), date('demande'), date(t='2026-12-17T17:30:01.000Z'), date(t='2026-12-24T17:30:00.000Z')):
            r = rep(d)
            self.assertEqual(banc.ecart_c_date_ppk(r, req, rg), [])
            self.assertEqual(r['corps']['summary']['date'], d)
        r = rep(None, 'aucune époque résolue (journal du 2026-12-17, date lue dans le journal)')
        self.assertEqual(len(banc.ecart_c_date_ppk(r, req, rg)), 1)
        self.assertEqual(r['corps']['error'], 'aucune époque résolue : ')
        for e in ('aucune époque résolue (journal du 2026-12-17, date donnée avec la demande)', 'autre erreur (journal du 2026-12-17)'):
            self.assertEqual(banc.ecart_c_date_ppk(rep(None, e), req, rg), [])
        self.assertEqual(banc.ecart_c_date_ppk(rep(date()), {'chemin': '/api/v1/bases'}, rg), [])
        l = json.dumps({'summary': {'date': date(), 'errors': 0}}, sort_keys=True)
        self.assertEqual(banc.ecart_c_date_ppk_base(rg, {'ppk_jobs': [l]}), ({'ppk_jobs': ['{"summary": {"errors": 0}}']}, []))
        self.assertEqual(banc.ecarts_c_du_scenario(rg, 'rovers')['ecarts_c_date_ppk'], [])

    def test_requetes_du_fichier_existent(self):
        # Chaque requête déclarée existe, une fois, dans chacun de ses scénarios ; aucun scénario inconnu.
        self.assertEqual(banc.ecarts_c_scenarios_inconnus(self.rg), [])
        for e in self.rg['ecarts_c_requetes_tous']:
            for s in e['scenarios']:
                scen = json.loads((banc.SCENARIOS / f'{s}.json').read_text())
                rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), s)
                self.assertEqual(banc.ecart_c_requetes_controle(scen, rg), [], (s, e['requetes']))
        # Préparation propre au C : sans sa remise en état, la suite du scénario serait faussée.
        scen = {'nom': 's', 'requetes': [{'nom': 'r', 'chemin': '/'}]}
        e = {'requetes': ['r'], 'rust': {'statut': 200}, 'c': {'statut': 200}, 'sql_avant': 'SELECT 1'}
        self.assertEqual(len(banc.ecart_c_requetes_controle(scen, {'ecarts_c_requetes': [e]})), 1)
        e['sql_apres'] = 'SELECT 2'
        self.assertEqual(banc.ecart_c_requetes_controle(scen, {'ecarts_c_requetes': [e]}), [])
        for e in self.rg['ecarts_c_corps_tous']:
            for s in e['scenarios']:
                scen = json.loads((banc.SCENARIOS / f'{s}.json').read_text())
                rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), s)
                self.assertEqual(banc.ecart_c_corps_controle(scen, rg), [], (s, e['requetes']))


BLOC = {'methode': 'POST', 'chemin': '/api/v1/moderation/blocks'}
LEVER = {'methode': 'DELETE', 'chemin': '/api/v1/moderation/blocks/${b1}'}
JOURNAL = {'methode': 'GET', 'chemin': '/api/v1/moderation/journal?limit=2'}
RUST_502 = {'statut': 502, 'entetes': {}, 'corps': {'code': 'caster_unavailable', 'error': 'x'}}


def c_200(pending=True):
    return {'statut': 200, 'entetes': {}, 'corps': {'id': 9, 'caster_pending': pending}}


class ReponsesEtJournal(unittest.TestCase):
    def setUp(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'rovers')

    def test_reponse_entiere_seulement_paire_declaree(self):
        for req in (BLOC, LEVER):
            a, b, commit = banc.ecart_c_reponse(RUST_502, c_200(), req, self.rg)
            self.assertEqual(commit, '197fa2006')
            self.assertEqual(a, b)
        # C sans caster_pending true, Rust autre statut ou autre code, autre route : comparés
        self.assertIsNone(banc.ecart_c_reponse(RUST_502, c_200(False), BLOC, self.rg)[2])
        self.assertIsNone(banc.ecart_c_reponse({**RUST_502, 'statut': 503}, c_200(), BLOC, self.rg)[2])
        self.assertIsNone(banc.ecart_c_reponse({**RUST_502, 'corps': {'code': 'autre'}}, c_200(), BLOC,
                                               self.rg)[2])
        self.assertIsNone(banc.ecart_c_reponse(RUST_502, {**c_200(), 'statut': 202}, BLOC, self.rg)[2])
        self.assertIsNone(banc.ecart_c_reponse(RUST_502, c_200(), {'methode': 'GET', 'chemin': BLOC['chemin']},
                                               self.rg)[2])

    def test_autre_scenario_rien(self):
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'caster')
        self.assertIsNone(banc.ecart_c_reponse(RUST_502, c_200(), BLOC, rg)[2])
        self.assertEqual(rg['ecarts_c_journaux'], {})

    def test_journaux_en_liste_par_scenario(self):
        # Une table peut avoir plusieurs entrées (liste), chacune limitée à ses scénarios.
        rov = banc.ecarts_c_du_scenario(banc.regles(), 'rovers')['ecarts_c_journaux']['moderation_log']
        self.assertEqual(rov['ou'], "details ? 'caster_pending'")
        cou = banc.ecarts_c_du_scenario(banc.regles(), 'courriel')['ecarts_c_journaux']['moderation_log']
        self.assertEqual(cou['ou'], "action = 'email_changed'")
        a = {'scenarios': ['s', 't'], 'ou': 'a', 'id': 'id', 'lecture': {}, 'commit': '1'}
        b = {'scenarios': ['s'], 'ou': 'b', 'id': 'id', 'lecture': {}, 'commit': '2'}
        self.assertEqual(banc.journal_c_du_scenario([a, b], 's')['ou'], '(a) OR (b)')
        self.assertEqual(banc.journal_c_du_scenario([a, b], 's')['commit'], '1, 2')
        self.assertIs(banc.journal_c_du_scenario([a, b], 't'), a)
        self.assertIs(banc.journal_c_du_scenario(a, 't'), a)
        self.assertIsNone(banc.journal_c_du_scenario([a, b], 'u'))
        self.assertEqual(len(banc.ecarts_c_scenarios_inconnus({'ecarts_c_journaux_tous': {'x': [a, b]}})), 3)

    def test_journal_entrees_retirees_et_renumerotees(self):
        ancien = banc.psql
        banc.psql = lambda st, db, q: '9\n11\n'
        try:
            r = {'statut': 200, 'entetes': {}, 'texte': 'x',
                 'corps': [{'id': 13}, {'id': 12}, {'id': 11, 'details': {'caster_pending': 'x'}}, {'id': 10},
                           {'id': 9, 'details': {'caster_pending': 'x'}}, {'id': 8}]}
            self.assertEqual(len(banc.ecart_c_journal(None, 'c', r, JOURNAL, self.rg)), 1)
            self.assertEqual(r['corps'], [{'id': 11}, {'id': 10}, {'id': 9}, {'id': 8}])
            self.assertNotIn('texte', r)
            # autre route : rien
            r2 = {'statut': 200, 'entetes': {}, 'corps': [{'id': 13}]}
            self.assertEqual(banc.ecart_c_journal(None, 'c', r2, BLOC, self.rg), [])
            self.assertEqual(r2['corps'], [{'id': 13}])
            banc.psql = lambda st, db, q: ''
            r3 = {'statut': 200, 'entetes': {}, 'corps': [{'id': 13}]}
            self.assertEqual(banc.ecart_c_journal(None, 'c', r3, JOURNAL, self.rg), [])
            self.assertEqual(r3['corps'], [{'id': 13}])
        finally:
            banc.psql = ancien


def rg_requetes(*entrees):
    return {'ecarts_c_requetes': list(entrees)}


HTML = 'text/html; charset=utf-8'


def page(statut, corps, ct=HTML):
    return {'statut': statut, 'entetes': {'content-type': [ct]}, 'corps': corps}


class Requetes(unittest.TestCase):
    """Rubrique « requetes » : autre adresse côté C, remplacements comptés, réponse déclarée."""

    E_REMPL = {'scenarios': ['s'], 'requetes': ['manuel'], 'chemin_c': '/manuel',
               'remplacements': [{'rust': 'Hub de RTK Community', 'c': 'RTKC Hub', 'fois': 2},
                                 {'rust': 'href="/aide"', 'c': 'href="/manuel"', 'fois': 1}],
               'raison': 'r', 'decision': 'd'}
    E_ETEINTE = {'scenarios': ['s'], 'requetes': ['vie'], 'rust': {'statut': 200, 'contient': 'Vie privée'},
                 'c': {'statut': 404, 'contient': 'éteinte', 'type': HTML}, 'raison': 'r', 'decision': 'd'}

    def test_choix_par_nom_ou_rang(self):
        rg = rg_requetes(self.E_REMPL, dict(self.E_ETEINTE, requetes=['#3']))
        self.assertIs(banc.ecart_c_requete({'nom': 'manuel'}, 0, rg), self.E_REMPL)
        self.assertIsNone(banc.ecart_c_requete({'nom': 'autre'}, 0, rg))
        self.assertEqual(banc.ecart_c_requete({}, 2, rg)['requetes'], ['#3'])
        self.assertIsNone(banc.ecart_c_requete({}, 1, rg))
        # une requête nommée ne répond pas à son rang
        self.assertIsNone(banc.ecart_c_requete({'nom': 'x'}, 2, rg))

    def test_remplacements_exacts(self):
        rust = page(200, '<title>Aide — Hub de RTK Community</title><b>Hub de RTK Community</b><a href="/aide">')
        c = page(200, '<title>Aide — RTKC Hub</title><b>RTKC Hub</b><a href="/manuel">')
        a, e = banc.ecart_c_remplacer(self.E_REMPL, rust)
        self.assertEqual(e, [])
        self.assertEqual(banc.ecarts(a, c), [])
        # la référence du Rust n'est pas modifiée (copie)
        self.assertIn('Hub de RTK Community', rust['corps'])

    def test_remplacements_contre_epreuves(self):
        # Rust : texte une fois de trop ou de moins -> écart (ancien comportement vérifié)
        for corps in ('<b>Hub de RTK Community</b><a href="/aide">',
                      '<b>Hub de RTK Community</b> Hub de RTK Community Hub de RTK Community <a href="/aide">'):
            _, e = banc.ecart_c_remplacer(self.E_REMPL, page(200, corps))
            self.assertTrue(e, corps)
        # C resté à l'ancien nom -> le corps attendu diffère (nouveau comportement vérifié)
        rust = page(200, '<b>Hub de RTK Community</b>Hub de RTK Community<a href="/aide">')
        a, e = banc.ecart_c_remplacer(self.E_REMPL, rust)
        self.assertEqual(e, [])
        self.assertTrue(banc.ecarts(a, page(200, '<b>Hub de RTK Community</b>RTKC Hub<a href="/manuel">')))
        self.assertTrue(banc.ecarts(a, page(200, '<b>RTKC Hub</b>RTKC Hub<a href="/aide">')))

    def test_remplacements_json(self):
        e = {'requetes': ['w'], 'remplacements': [{'rust': 'Hub de RTK Community', 'c': 'RTKC Hub', 'fois': 1}]}
        rust = {'statut': 200, 'entetes': {}, 'corps': {'name': 'Hub de RTK Community', 'v': 1, 'l': ['x']},
                'texte': '{"name":"Hub de RTK Community","v":1,"l":["x"]}'}
        a, err = banc.ecart_c_remplacer(e, rust)
        self.assertEqual(err, [])
        self.assertEqual(a['corps']['name'], 'RTKC Hub')
        self.assertEqual(a['texte'], '{"name":"RTKC Hub","v":1,"l":["x"]}')

    def test_reponse_declaree(self):
        e = self.E_ETEINTE
        rust, c = page(200, '<h1>Vie privée</h1>'), page(404, 'Cette page est éteinte sur ce hub.')
        self.assertEqual(banc.ecart_c_verifier(e['rust'], rust, 'Rust') + banc.ecart_c_verifier(e['c'], c, 'C'), [])
        # contre-épreuves : ancien comportement du Rust différent, C différent (statut, texte, type)
        self.assertTrue(banc.ecart_c_verifier(e['rust'], page(404, 'Vie privée'), 'Rust'))
        self.assertTrue(banc.ecart_c_verifier(e['rust'], page(200, 'autre'), 'Rust'))
        self.assertTrue(banc.ecart_c_verifier(e['c'], page(200, 'éteinte'), 'C'))
        self.assertTrue(banc.ecart_c_verifier(e['c'], page(404, 'autre'), 'C'))
        self.assertTrue(banc.ecart_c_verifier(e['c'], page(404, 'éteinte', 'text/plain'), 'C'))

    def test_entetes_et_corps_vide(self):
        d = {'statut': 302, 'entetes': {'location': '/vigie/accueil.html'}, 'corps_vide': True}
        ok = {'statut': 302, 'entetes': {'location': ['/vigie/accueil.html']}, 'corps': ''}
        self.assertEqual(banc.ecart_c_verifier(d, ok, 'C'), [])
        self.assertTrue(banc.ecart_c_verifier(d, dict(ok, entetes={'location': ['/']}), 'C'))
        self.assertTrue(banc.ecart_c_verifier(d, dict(ok, corps='<html>'), 'C'))

    def test_controle_des_declarations(self):
        scen = {'nom': 's', 'requetes': [{'nom': 'manuel'}, {'nom': 'vie'}, {}]}
        self.assertEqual(banc.ecart_c_requetes_controle(scen, rg_requetes(self.E_REMPL, self.E_ETEINTE)), [])
        self.assertEqual(banc.ecart_c_requetes_controle(scen, rg_requetes(dict(self.E_ETEINTE, requetes=['#3']))), [])
        # requête inconnue, en double, rang hors du scénario, entrée vide, « c » sans « rust »
        for e in (dict(self.E_REMPL, requetes=['absente']), dict(self.E_ETEINTE, requetes=['#9']),
                  {'requetes': ['manuel'], 'raison': 'r', 'decision': 'd'},
                  {'requetes': ['vie'], 'c': {'statut': 404}, 'raison': 'r', 'decision': 'd'}):
            self.assertTrue(banc.ecart_c_requetes_controle(scen, rg_requetes(e)), e)
        double = {'nom': 's', 'requetes': [{'nom': 'manuel'}, {'nom': 'manuel'}]}
        self.assertTrue(banc.ecart_c_requetes_controle(double, rg_requetes(self.E_REMPL)))

    def test_scenario_inconnu(self):
        rg = {'ecarts_c_requetes_tous': [dict(self.E_REMPL, scenarios=['nexiste_pas'])]}
        self.assertEqual(len(banc.ecarts_c_scenarios_inconnus(rg)), 1)

    # Rubrique « corps_c » : champs ajoutés au corps JSON envoyé au hub C seulement.
    E_CORPS = {'scenarios': ['s'], 'requetes': ['canaux'], 'json': {'current_password': '${mdp}'},
               'raison': 'r', 'decision': 'd'}

    def test_corps_c_ajoute_sans_toucher_au_scenario(self):
        rg = {'ecarts_c_corps': [self.E_CORPS]}
        req = {'nom': 'canaux', 'methode': 'PATCH', 'chemin': '/api/v1/me/channels', 'json': {'email': 'a@b.invalid'}}
        self.assertIs(banc.ecart_c_corps(req, 0, rg), self.E_CORPS)
        self.assertIsNone(banc.ecart_c_corps({'nom': 'autre'}, 0, rg))
        self.assertIsNone(banc.ecart_c_corps(req, 0, {}))
        pour_c = banc.requete_corps_c(req, self.E_CORPS)
        self.assertEqual(pour_c['json'], {'email': 'a@b.invalid', 'current_password': '${mdp}'})
        self.assertEqual(req['json'], {'email': 'a@b.invalid'})  # la requête du Rust n'a pas changé
        # Octets envoyés : le champ est dans le corps du C, la variable remplacée ; rien chez le Rust.
        c = banc.construire(pour_c, {'mdp': 'secret-du-passage'}, 1)
        r = banc.construire(req, {'mdp': 'secret-du-passage'}, 1)
        self.assertIn(b'"current_password": "secret-du-passage"', c)
        self.assertNotIn(b'current_password', r)
        self.assertNotIn(b'secret-du-passage', r)
        # Ce qui est dit à chaque passage ne contient jamais la valeur du passage.
        self.assertIn('${mdp}', banc.ecart_c_corps_dire(self.E_CORPS))

    def test_corps_c_controle_des_declarations(self):
        scen = {'nom': 's', 'requetes': [{'nom': 'canaux', 'json': {'email': 'a'}}, {'nom': 'lire'},
                                         {'nom': 'brut', 'corps': '['}]}
        rg = lambda *e: {'ecarts_c_corps': list(e)}  # noqa: E731
        self.assertEqual(banc.ecart_c_corps_controle(scen, rg(self.E_CORPS)), [])
        # requête absente, sans corps JSON, corps texte, champ déjà présent, rien à ajouter, nommée deux fois
        for e in (dict(self.E_CORPS, requetes=['absente']), dict(self.E_CORPS, requetes=['lire']),
                  dict(self.E_CORPS, requetes=['brut']), dict(self.E_CORPS, json={'email': 'b'}),
                  dict(self.E_CORPS, json={}), {k: v for k, v in self.E_CORPS.items() if k != 'json'}):
            self.assertTrue(banc.ecart_c_corps_controle(scen, rg(e)), e)
        self.assertTrue(banc.ecart_c_corps_controle(scen, rg(self.E_CORPS, self.E_CORPS)))
        double = {'nom': 's', 'requetes': [{'nom': 'canaux', 'json': {}}, {'nom': 'canaux', 'json': {}}]}
        self.assertTrue(banc.ecart_c_corps_controle(double, rg(self.E_CORPS)))
        inconnu = {'ecarts_c_corps_tous': [dict(self.E_CORPS, scenarios=['nexiste_pas'])]}
        self.assertEqual(len(banc.ecarts_c_scenarios_inconnus(inconnu)), 1)

    def test_tables_en_liste(self):
        ancien = banc.ECARTS_C
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / 'e.json'
            f.write_text(json.dumps({'tables': {'settings': [{'ou': "key = 'a'"}, {'ou': "key = 'b'"}]}}))
            banc.ECARTS_C = f
            try:
                rg = banc.regles()
            finally:
                banc.ECARTS_C = ancien
        v = rg['ecarts_voulus']['settings']
        self.assertIn("key = 'a'", v)
        self.assertIn("key = 'b'", v)


def serde(v):
    """Texte compact à clés triées, comme mh_json_dump (serde_json)."""
    return json.dumps(v, ensure_ascii=False, separators=(',', ':'), sort_keys=True)


class Scores(unittest.TestCase):
    MON = {'methode': 'GET', 'chemin': '/api/v1/monitoring'}

    def setUp(self):
        self.rg = banc.regles()
        self.assertTrue(self.rg['ecarts_c_scores'], 'déclaration « scores » absente de ecarts_c.json')

    @staticmethod
    def paire():
        rust = [{'at': '2026-12-18T00:57:00+00:00', 'by_sys': {'G': 2}, 'followed': True, 'health_score': 87, 'mountpoint': 'LYON1'},
                {'at': None, 'by_sys': None, 'followed': True, 'health_score': 91, 'mountpoint': 'PARIS2'},
                {'at': None, 'by_sys': None, 'followed': False, 'health_score': None, 'mountpoint': 'PROX3'}]
        c = json.loads(json.dumps(rust))
        c[0].update(health_score=None, score_etat='muette', dernier_score=87, dernier_score_at='2026-12-18T00:57:00+00:00',
                    silence_s=11520, derniere_donnee='2026-12-18T00:57:10+00:00')
        c[1].update(score_etat='actuel')
        c[2].update(score_etat='sans_score')
        return rust, c

    def test_retour_au_rust_corps_et_texte(self):
        rust, c = self.paire()
        r = {'statut': 200, 'entetes': {}, 'corps': c, 'texte': serde(c)}
        self.assertEqual(len(banc.ecart_c_scores(r, self.MON, self.rg)), 1)
        self.assertEqual(r['corps'], rust)
        self.assertEqual(r['texte'], serde(rust))

    def test_autres_routes_et_methodes(self):
        for req in ({'methode': 'POST', 'chemin': '/api/v1/monitoring'}, {'methode': 'GET', 'chemin': '/api/v1/alerts'},
                    {'methode': 'GET', 'chemin': '/api/v1/bases/LYON1/sky'}):
            _, c = self.paire()
            r = {'statut': 200, 'entetes': {}, 'corps': c, 'texte': serde(c)}
            self.assertEqual(banc.ecart_c_scores(r, req, self.rg), [], req)
            self.assertEqual(r['corps'][0]['score_etat'], 'muette')

    def test_routes_declarees(self):
        _, c = self.paire()
        for ch in ('/api/v1/monitoring?x=1', '/api/v1/bases', '/api/v1/bases?q=lyon', '/api/v1/bases/LYON1',
                   '/api/v1/rovers/map', '/api/v1/agent/brief'):
            r = {'statut': 200, 'entetes': {}, 'corps': json.loads(json.dumps(c))}
            self.assertEqual(len(banc.ecart_c_scores(r, {'methode': 'GET', 'chemin': ch}, self.rg)), 1, ch)

    def test_carte_et_objet(self):
        rust = {'features': [{'properties': {'kind': 'base', 'mountpoint': 'LYON1', 'score': 87}, 'type': 'Feature'},
                             {'properties': {'kind': 'rover', 'mountpoint': 'LYON1'}, 'type': 'Feature'}], 'type': 'FeatureCollection'}
        c = json.loads(json.dumps(rust))
        c['features'][0]['properties'].update(score=None, score_etat='muette', dernier_score=87, dernier_score_at=None,
                                              silence_s=None, derniere_donnee=None)
        r = {'statut': 200, 'entetes': {}, 'corps': c, 'texte': serde(c)}
        banc.ecart_c_scores(r, {'methode': 'GET', 'chemin': '/api/v1/rovers/map'}, self.rg)
        self.assertEqual((r['corps'], r['texte']), (rust, serde(rust)))
        rust = {'health_score': 100, 'identifier': 'Lyon', 'mountpoint': 'LYON1'}
        c = dict(rust, health_score=None, score_etat='ancien', dernier_score=100, dernier_score_at='2026-12-18T00:00:00+00:00')
        r = {'statut': 200, 'entetes': {}, 'corps': c}
        banc.ecart_c_scores(r, {'methode': 'GET', 'chemin': '/api/v1/bases/LYON1'}, self.rg)
        self.assertEqual(r['corps'], rust)

    def test_sans_marque_rien_ne_change(self):
        rust, _ = self.paire()
        r = {'statut': 200, 'entetes': {}, 'corps': json.loads(json.dumps(rust)), 'texte': serde(rust)}
        self.assertEqual(banc.ecart_c_scores(r, self.MON, self.rg), [])
        self.assertEqual((r['corps'], r['texte']), (rust, serde(rust)))

    def test_texte_d_une_autre_forme_retire(self):
        _, c = self.paire()
        r = {'statut': 200, 'entetes': {}, 'corps': c, 'texte': json.dumps(c, indent=1)}
        banc.ecart_c_scores(r, self.MON, self.rg)
        self.assertNotIn('texte', r)

    def test_dernier_score_faux_reste_un_ecart(self):
        # Le C ne peut pas changer le chiffre : il est remis tel qu'il l'a mis de côté, et comparé.
        rust, c = self.paire()
        c[0]['dernier_score'] = 12
        r = {'statut': 200, 'entetes': {}, 'corps': c, 'texte': serde(c)}
        banc.ecart_c_scores(r, self.MON, self.rg)
        self.assertNotEqual(r['corps'], rust)
        self.assertNotEqual(r['texte'], serde(rust))


def ligne_mig(version, description, checksum):
    return json.dumps({'checksum': checksum, 'description': description, 'execution_time': '<duree>',
                       'installed_on': '<horodatage>', 'success': True, 'version': version},
                      sort_keys=True, ensure_ascii=False)


class ApresLeGel(unittest.TestCase):
    """Migration changée et colonnes retirées après le gel de la référence (bases_rejouees)."""

    def setUp(self):
        self.rg = banc.regles()
        e = self.rg['ecarts_c_empreintes'][0]
        self.v, self.rust, self.c = e['version'], '\\x' + e['rust'], '\\x' + e['c']
        self.aj_ref, self.aj = banc.bases_rejouees(self.rg, {'nom': 'courriel'})

    def test_empreinte_declaree_remplacee(self):
        ref = {'_sqlx_migrations': [ligne_mig(self.v, 'bases regles', self.rust)]}
        v = {'_sqlx_migrations': [ligne_mig(self.v, 'bases regles', self.c)]}
        self.assertEqual(banc.comparer_bases(self.aj_ref(ref), self.aj(ref, v)), [])

    def test_autre_empreinte_reste_un_ecart(self):
        ref = {'_sqlx_migrations': [ligne_mig(self.v, 'bases regles', self.rust)]}
        for autre in ('\\x' + '0' * 96, self.c[:-1] + '0'):
            v = {'_sqlx_migrations': [ligne_mig(self.v, 'bases regles', autre)]}
            self.assertTrue(banc.comparer_bases(self.aj_ref(ref), self.aj(ref, v)), autre)
        # même empreinte, autre version : pas remplacée
        v = {'_sqlx_migrations': [ligne_mig(self.v + 1, 'bases regles', self.c)]}
        self.assertTrue(banc.comparer_bases(self.aj_ref(ref), self.aj(ref, v)))

    def test_lignes_de_la_reference_remises_dans_l_ordre(self):
        # La publication a réécrit des textes de la référence sans la retrier.
        a, b = ligne_mig(1, 'b', '\\x01'), ligne_mig(2, 'a', '\\x02')
        ref = {'_sqlx_migrations': [b, a] if b > a else [a, b]}
        ref['_sqlx_migrations'].reverse()
        self.assertEqual(self.aj_ref(ref)['_sqlx_migrations'], sorted(ref['_sqlx_migrations']))

    def test_colonnes_retirees_remises_a_null(self):
        ligne = {'id': 1, 'device_key': 'k'}
        ref = {'rover_devices': [json.dumps(dict(ligne, kind_declared=None, kind_declared_at=None), sort_keys=True)]}
        v = {'rover_devices': [json.dumps(ligne, sort_keys=True)]}
        self.assertEqual(banc.comparer_bases(self.aj_ref(ref), self.aj(ref, v)), [])
        # une valeur non nulle dans la référence reste un écart
        ref2 = {'rover_devices': [json.dumps(dict(ligne, kind_declared='rtk', kind_declared_at=None), sort_keys=True)]}
        self.assertTrue(banc.comparer_bases(self.aj_ref(ref2), self.aj(ref2, v)))
        # une autre table n'est pas touchée
        v2 = {'rovers': [json.dumps(ligne, sort_keys=True)]}
        ref3 = {'rovers': [json.dumps(dict(ligne, kind_declared=None), sort_keys=True)]}
        self.assertTrue(banc.comparer_bases(self.aj_ref(ref3), self.aj(ref3, v2)))

    def test_migrations_posterieures_declarees(self):
        conds = [x['ou'] for x in json.loads(banc.ECARTS_C.read_text())['tables']['_sqlx_migrations']]
        for v in (161, 165, 181, 182, 183, 184, 185, 186, 187, 188):
            self.assertTrue(any(c.startswith(f'version = {v} AND') for c in conds), v)
        self.assertFalse(any(c.startswith('version = 164 AND') for c in conds))

    def test_ligne_de_migration_obligatoire(self):
        from unittest.mock import patch
        rg = banc.regles()
        self.assertIn('83bae52', [e['commit'] for e in rg['migrations_requises']])
        for nombre in ('0', '1', '2'):
            erreurs = []
            with patch.object(banc, 'psql', return_value=nombre):
                banc.controler_migrations(None, 'base', rg, erreurs)
            self.assertEqual(bool(erreurs), nombre != '1')

    def test_index_dernier_releve_empreinte_exacte(self):
        import hashlib
        import donnees_hub
        chemin = donnees_hub.migrations() / '0188_host_metrics_dernier.sql'
        somme = hashlib.sha384(chemin.read_bytes()).hexdigest()
        entree = [e['ou'] for e in json.loads(banc.ECARTS_C.read_text())['tables']['_sqlx_migrations']
                  if e['ou'].startswith('version = 188 ')]
        self.assertEqual(entree, ["version = 188 AND description = 'host metrics dernier' AND success IS TRUE "
                                  f"AND encode(checksum, 'hex') = '{somme}'"])


class ContexteIA(unittest.TestCase):
    """Contexte envoyé au fournisseur d'IA : ajouts du score des bases muettes retirés (contexte_ia)."""

    def setUp(self):
        self.rg = banc.regles()
        self.e = self.rg['ecarts_c_contexte_ia'][0]

    def appel(self, base):
        ctx = {'alerts_open': [], 'bases': [base], 'z': 1}
        return [{'corps': {'messages': [{'role': 'user', 'content': 'Résumé de situation du hub (JSON) :\n\n'
                                         + serde(ctx) + "\n\nQuestion de l'opérateur : x"}]}}]

    def test_ajouts_retires_texte_compris(self):
        rust = self.appel({'health_score': None, 'mountpoint': 'A', 'state': 'active'})
        c = self.appel({'health_score': None, 'mountpoint': 'A', 'score_etat': 'sans_score', 'state': 'active'})
        self.assertTrue(banc.contexte_ia_c(c, self.rg))
        self.assertEqual(c, rust)

    def test_sans_ajout_rien(self):
        rust = self.appel({'health_score': None, 'mountpoint': 'A', 'state': 'active'})
        c = json.loads(json.dumps(rust))
        self.assertEqual(banc.contexte_ia_c(c, self.rg), [])
        self.assertEqual(c, rust)

    def test_autre_contenu_reste_compare(self):
        rust = self.appel({'health_score': None, 'mountpoint': 'A', 'state': 'active'})
        c = self.appel({'health_score': None, 'mountpoint': 'B', 'score_etat': 'sans_score', 'state': 'active'})
        banc.contexte_ia_c(c, self.rg)
        self.assertNotEqual(c, rust)


class ElementsEtValeurs(unittest.TestCase):
    STATUS = {'methode': 'GET', 'chemin': '/api/v1/station/status'}

    def setUp(self):
        self.rg = banc.regles()

    def test_element_retire_corps_et_texte(self):
        c = {'features': ['agents', 'fleet_context', 'osnma'], 'x': 1}
        r = {'statut': 200, 'corps': json.loads(json.dumps(c)), 'texte': serde(c)}
        self.assertEqual(len(banc.ecart_c_elements(r, self.STATUS, self.rg)), 1)
        rust = {'features': ['agents', 'fleet_context'], 'x': 1}
        self.assertEqual((r['corps'], r['texte']), (rust, serde(rust)))
        r = {'statut': 200, 'corps': json.loads(json.dumps(c))}
        self.assertTrue(banc.ecart_c_elements(r, {'methode': 'GET', 'chemin': '/api/v1/streams/A/health'}, self.rg))

    def test_element_ailleurs_garde(self):
        for req in ({'methode': 'POST', 'chemin': '/api/v1/station/status'},
                    {'methode': 'GET', 'chemin': '/api/v1/stations'}):
            r = {'statut': 200, 'corps': {'features': ['agents', 'osnma']}}
            self.assertEqual(banc.ecart_c_elements(r, req, self.rg), [], req)
            self.assertIn('osnma', r['corps']['features'])
        r = {'statut': 200, 'corps': {'features': ['agents', 'autre']}}
        self.assertEqual(banc.ecart_c_elements(r, self.STATUS, self.rg), [])

    def test_valeur_declaree_des_deux_cotes(self):
        scen = {'nom': 'vbs_decide'}
        req = {'nom': 'état : vbsd est un dossier (présent)'}
        a = {'statut': 200, 'corps': {'decide_available': True, 'k': 1}}
        b = {'statut': 200, 'corps': {'decide_available': False, 'k': 1},
             'texte': serde({'decide_available': False, 'k': 1})}
        b2, dits = banc.ecart_c_valeurs(a, b, req, scen, self.rg)
        self.assertTrue(dits)
        self.assertEqual(b2['corps'], a['corps'])
        self.assertEqual(b2['texte'], serde(a['corps']))
        # Rust autre que déclaré, autre requête, autre scénario : rien
        for a2, req2, sc2 in (({'statut': 200, 'corps': {'decide_available': False, 'k': 1}}, req, scen),
                              (a, {'nom': 'état : vbsd absent'}, scen), (a, req, {'nom': 'vbs_routes'})):
            b3, dits = banc.ecart_c_valeurs(a2, b, req2, sc2, self.rg)
            self.assertEqual((b3, dits), (b, []))


class DureeSurveillance(unittest.TestCase):
    def ligne(self, duree=7383.5, annonce='2.1', cause='micro-ordinateur, alimentation ou accès internet'):
        return {'mountpoint': 'W_SILENT', 'verdict': 'silent', 'evidence': {'silent_s': duree},
                'summary': f'station hors ligne depuis {annonce} h : {cause}'}

    def test_duree_seulement_pour_le_scenario_declare(self):
        rg = banc.regles()
        for nom, attendu in [('surveillance_vbs', True), ('surveillance', False), ('autre', False)]:
            self.assertIs(banc.regles_scenario(rg, {'nom': nom})['duree_surveillance'], attendu)
        rg['ecart_duree_surveillance']['scenarios'] = ['inconnu_xyz']
        self.assertEqual(len(banc.ecarts_c_scenarios_inconnus(rg)), 1)
        self.assertFalse(banc.regles_scenario(rg, {'nom': 'surveillance_vbs'})['duree_surveillance'])

    def test_arrondi_au_passage_reel_puis_a_la_date_du_premier_constat(self):
        for duree, texte in ((7379.5, '2.0'), (7383.5, '2.1')):
            r = self.ligne(duree, texte)
            banc.duree_surveillance(r, 7259.3, duree + 0.1)
            self.assertEqual(r['summary'], self.ligne(annonce='2.0')['summary'])
            self.assertEqual(r['evidence']['silent_s'], duree)

    def test_aucun_masquage_d_une_duree_erronee(self):
        for r in (self.ligne(7383.5, '2.0'), self.ligne(7379.5, '2.1'), self.ligne(8000.0, '2.2'),
                  self.ligne(7200, '2.0'), self.ligne(None), self.ligne(True), self.ligne(0),
                  self.ligne(7383.5, '2.10')):
            with self.assertRaises(ValueError):
                banc.duree_surveillance(r, 7259.3, 7383.6)

    def test_duree_du_premier_cycle_seulement_si_le_releve_est_initial(self):
        r = self.ligne(7259.3, '2.0')
        banc.duree_surveillance(r, 7259.3, 7259.3)
        with self.assertRaises(ValueError):
            banc.duree_surveillance(r, 7259.3, 7383.6)

    def test_cause_et_autres_stations_conservees(self):
        r = self.ligne(cause='autre cause')
        banc.duree_surveillance(r, 7259.3, 7383.6)
        self.assertTrue(r['summary'].endswith(' : autre cause'))
        for cle, valeur in (('mountpoint', 'AUTRE'), ('verdict', 'ok')):
            autre = dict(self.ligne(), **{cle: valeur})
            avant = dict(autre)
            banc.duree_surveillance(autre, 7259.3, 7383.6)
            self.assertEqual(autre, avant)


class ContratsMetier(unittest.TestCase):
    def requete(self, scenario, nom):
        rg = banc.ecarts_c_du_scenario(banc.regles(), scenario)
        scen = json.loads((banc.SCENARIOS / f'{scenario}.json').read_text())
        i, req = next((i, r) for i, r in enumerate(scen['requetes']) if r.get('nom') == nom)
        e = banc.ecart_c_requete(req, i, rg)
        self.assertIsNotNone(e)
        return e, req

    def test_vbs_lecteur_sept_champs_et_ordre_des_sessions(self):
        e, req = self.requete('vbs_hub', 'rovers servis')
        self.assertEqual(e['contrat'], 'vbs_lecteur')
        def ligne(i):
            return dict(session_id=i, duration_s='<duration_s>', vbs_active=True, ttff_s=5,
                        virtual_mountpoint=None, fix_losses=0, fix_pct=90.0)

        details = dict(ip='exemple', lat=44, lon=3, user_agent='essai', nsats=8, quality=4, caster_id=902,
                       software='exemple', distance_km=5.0, time_vbs_s=20, started_at='<started_at>')
        details['class'] = 'statique'
        a = dict(statut=200, corps=[dict(ligne(i), **details) for i in (2, 1)])
        c = dict(statut=200, corps=[ligne(2), ligne(1)])
        attendu, erreurs = banc.ecart_c_contrat(e, req, a)
        self.assertEqual(erreurs, [])
        self.assertEqual(attendu, c)
        self.assertIn('ip', a['corps'][0])
        for champ in banc.INDICATEURS_VBS:
            with self.subTest(public=champ):
                incomplet = ligne(1)
                del incomplet[champ]
                self.assertTrue(banc.ecarts(attendu, dict(c, corps=[ligne(2), incomplet])))
        declarations = e['champs_absents_lecteur']
        self.assertEqual(set(declarations), set(details))
        for champ in details:
            with self.subTest(champ=champ):
                incomplet = dict(declarations)
                del incomplet[champ]
                for faux in (incomplet, {**declarations, champ: ' '}):
                    self.assertTrue(banc.ecart_c_contrat(dict(e, champs_absents_lecteur=faux), req, a)[1])
                fuite = dict(ligne(1), **{champ: details[champ]})
                self.assertTrue(banc.ecarts(attendu, dict(c, corps=[ligne(2), fuite])))
        trop = dict(declarations, session_id='identifiant')
        self.assertTrue(banc.ecart_c_contrat(dict(e, champs_absents_lecteur=trop), req, a)[1])
        for lieu in ('ip', 'lat', 'software', 'inconnu'):
            self.assertTrue(banc.ecarts(attendu, dict(c, corps=[ligne(2), dict(ligne(1), **{lieu: None})])))
        for v in ([ligne(1), ligne(2)], [ligne(2)], [dict(ligne(2), ttff_s=4), ligne(1)]):
            self.assertTrue(banc.ecarts(attendu, dict(c, corps=v)))
        for req2 in (dict(req, chemin='/autre'), dict(req, methode='POST'), dict(req, entetes={})):
            self.assertTrue(banc.ecart_c_contrat(e, req2, a)[1])
        for v in ([], [ligne(1), ligne(2)], [dict(a['corps'][0], autre=1), a['corps'][1]]):
            self.assertTrue(banc.ecart_c_contrat(e, req, dict(a, corps=v))[1])

    def test_501_ne_dispense_ni_contrat_ni_refus_ppp(self):
        rep = {'statut': 501, 'corps': {'code': 'not_converted'}}
        self.assertTrue(banc.non_convertie(rep, None, False))
        for nom in ('vbs_lecteur', 'ppp_atomique'):
            self.assertFalse(banc.non_convertie(rep, {'contrat': nom}, False))
        self.assertFalse(banc.non_convertie(rep, None, True))
        self.assertFalse(banc.non_convertie(dict(rep, statut=500), None, False))

    def test_patch_ppp_refuses_y_compris_sans_droit(self):
        reqs = json.loads((banc.SCENARIOS / 'moteur_ppp.json').read_text())['requetes']
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'moteur_ppp')
        refus = [r['statut'] for r in reqs if banc.refus_reglage_ppp(rg, r)]
        self.assertEqual(sorted(refus), [400] * 10 + [401, 403])
        for statut in (400, 401, 403):
            r = dict(methode='PATCH', chemin='/api/v1/ppp', statut=statut)
            self.assertFalse(banc.refus_reglage_ppp(rg, dict(r, methode='GET')))
            self.assertFalse(banc.refus_reglage_ppp(banc.ecarts_c_du_scenario(banc.regles(), 'autre'), r))

    def test_vbs_brut_y_compris_duree_masquee(self):
        avant, apres = [[2, 3600], [1, 7200]], [[2, 3601], [1, 7201]]
        a = dict(session_id=2, duration_s=3601, vbs_active=False, ttff_s=30,
                 virtual_mountpoint='LOC1', fix_losses=0, fix_pct=0.0)
        b = dict(session_id=1, duration_s=7200, vbs_active=True, ttff_s=12.5,
                 virtual_mountpoint=None, fix_losses=1, fix_pct=83.3)

        def verifier(lignes):
            return banc.ecarts_lecteur_vbs(json.dumps(lignes).encode(), avant, apres)

        self.assertEqual(verifier([a, b]), [])
        for lignes in ([], [a], [b, a], [a, a], [a, dict(b, ip='exemple')]):
            self.assertTrue(verifier(lignes))
        for champ, v in (('duration_s', {'ip': 'exemple'}), ('duration_s', '3600'), ('duration_s', 3600.0),
                         ('duration_s', None), ('duration_s', 3599), ('duration_s', 3602), ('duration_s', -1),
                         ('session_id', 2.0), ('vbs_active', 0), ('ttff_s', True), ('virtual_mountpoint', {}),
                         ('fix_losses', False), ('fix_pct', 101), ('fix_pct', False)):
            self.assertTrue(verifier([dict(a, **{champ: v}), b]), (champ, v))
        self.assertTrue(verifier([a, dict(b, duration_s={'position': 'exemple'})]))
        self.assertTrue(banc.ecarts_lecteur_vbs(b'{', avant, apres))

    def test_ppp_apres_refus_reglages_seuls_et_texte_exact(self):
        def rep(corps):
            return dict(statut=200, corps=corps, texte=json.dumps(corps, separators=(',', ':')))

        initial = dict(ar=True, log_interval_s=5.0, rtk_max_km=500.0, ssr_mountpoint='SSR00HUB0', autre=2)
        for nom, ar, mp in (('réglages : entier pour un réel', False, 'CLK93'),
                            ('réglages : nulls', False, 'CLK93'),
                            ('réglages : champ inconnu', True, 'CLK93'),
                            ('réglages : mountpoint vide de blancs', True, 'SSR00HUB0'),
                            ('état PPP final', True, 'SSR00HUB0')):
            e, req = self.requete('moteur_ppp', nom)
            self.assertEqual(e['contrat'], 'ppp_atomique')
            def forme(v):
                return rep(dict(settings=v, bases=[initial])) if req['methode'] == 'GET' else rep(v)
            a = forme(initial)
            c = forme(dict(initial, ar=ar, ssr_mountpoint=mp, log_interval_s=3600.0, rtk_max_km=1.0))
            attendu, erreurs = banc.ecart_c_contrat(e, req, a)
            self.assertEqual(erreurs, [])
            self.assertEqual(attendu, c)
            self.assertEqual(a, forme(initial))
            for faux in (a, dict(c, statut=400), dict(c, texte=c['texte'] + ' '),
                         dict(c, corps=dict(c['corps'], autre=3))):
                self.assertTrue(banc.ecarts(attendu, faux))
            for faux in (dict(a, statut=400), dict(a, texte='{}'), forme(dict(initial, ar=1)),
                         forme(dict(initial, log_interval_s=5)), forme(dict(initial, rtk_max_km=499.0))):
                self.assertTrue(banc.ecart_c_contrat(e, req, faux)[1])

    def test_ppp_ligne_finale_autres_champs_et_autres_tables_conserves(self):
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'moteur_ppp')
        def etat(log, km):
            ligne = dict(ppp_log_interval_s=log, rtk_max_km=km, autre=7)
            return {'ssr_config': [json.dumps(ligne, sort_keys=True)], 'bases': ['{}']}

        a, c = etat(5, 500), etat(3600, 1)
        attendu, erreurs = banc.ecart_c_base_ppp(rg, a)
        self.assertEqual(erreurs, [])
        self.assertEqual(attendu, c)
        self.assertEqual(a, etat(5, 500))
        for faux in (a, etat(3600, 500), etat(5, 1), dict(c, bases=[]), dict(c, ssr_config=[])):
            self.assertTrue(banc.comparer_bases(attendu, faux))
        for faux in (etat(5.0, 500), etat(5, 499), dict(a, ssr_config=[]), dict(a, ssr_config=a['ssr_config'] * 2)):
            self.assertTrue(banc.ecart_c_base_ppp(rg, faux)[1])
        self.assertEqual(banc.ecart_c_base_ppp({}, a), (a, []))


class LectureGroupee(unittest.TestCase):
    def test_tables_vides_doublons_et_journaux(self):
        from unittest.mock import patch
        rg = {'lignes_comparees': {'a': 'active'}, 'ecarts_voulus': {'a': 'retire'},
              'ecarts_c_journaux': {'b': {'id': 'numero', 'ou': 'interne'}}}
        lignes = '[1,0,[4,7],[]]\n[0,2,[],[{"v":"a|b"},{"v":"a|b"}]]\n'
        with patch.object(banc, 'psql', return_value=lignes) as lire:
            releve = banc.lire_tables({}, 'test', rg, ['a', 'b'], False)
            lire.assert_called_once()
            sql = lire.call_args.args[2]
            self.assertIn('(active) AND NOT (retire)', sql)
            self.assertIn('AND NOT (interne)', sql)
            self.assertEqual(releve['b'], (0, [4, 7], []))
            self.assertEqual(releve['a'], (2, [], [{'v': 'a|b'}, {'v': 'a|b'}]))
            banc.lire_tables({}, 'test', rg, ['a', 'b'], True)
            self.assertNotIn('interne', lire.call_args.args[2])

    def test_releve_incomplet_ou_incoherent(self):
        from unittest.mock import patch
        for donnees in ('', '[0,0,[],[]]\n[0,0,[],[]]', '[1,0,[],[]]', '[-1,0,[],[]]',
                        '[0,0,[],null]', '[0,-1,[],[]]', '[0,0,[],'):
            with self.subTest(donnees=donnees), patch.object(banc, 'psql', return_value=donnees):
                with self.assertRaises(ValueError):
                    banc.lire_tables({}, 'test', {}, ['a'], False)


class ValeursRinex(unittest.TestCase):
    def test_receipt(self):
        ec = json.loads((Path(__file__).parent / 'ecarts_c.json').read_text(encoding='utf-8'))
        rg = {'ecarts_c_valeurs': ec['valeurs']}
        scen, req = {'nom': 'rovers_rinex'}, {'nom': 'fichiers j1'}
        a = {'corps': {'receipt': {'epochs': 40, 'expected_epochs': 41, 'coverage_pct': 97.6}, 'state': 'partial'}}
        b = {'corps': {'receipt': {'epochs': 40, 'expected_epochs': 40, 'coverage_pct': 100.0}, 'state': 'done'}}
        self.assertEqual(banc.ecart_c_valeurs(a, b, req, scen, rg)[0], a)
        self.assertNotEqual(banc.ecart_c_valeurs(a, b, {}, scen, rg)[0], a)
        b['corps']['receipt']['epochs'] = 39
        self.assertNotEqual(banc.ecart_c_valeurs(a, b, req, scen, rg)[0], a)
        a['corps']['receipt']['interval_s'] = 30
        db = {'rinex_jobs': [json.dumps(a['corps'])]}
        cible = banc.reference_rinex(rg, scen, db)
        ligne = json.loads(cible['rinex_jobs'][0])
        self.assertEqual(ligne['receipt']['epochs'], 40)
        self.assertEqual(ligne['receipt']['expected_epochs'], 40)
        self.assertEqual(ligne['state'], 'done')
        self.assertEqual(banc.reference_rinex(rg, {'nom': 'autre'}, db), db)


class RegistreCouverture(unittest.TestCase):
    def setUp(self):
        self.declaration = json.loads(banc.ECARTS_C.read_text())['couverture_vbs']
        self.c = banc.CouvertureVbs('vbs_couverture', self.declaration)

    def test_perimetre_documente(self):
        self.assertEqual(set(self.declaration['scenarios']), banc.CouvertureVbs.noms)
        for k in ('raison', 'decision', 'commit'):
            self.assertTrue(self.declaration[k].strip())
        self.assertEqual(banc.CouvertureVbs('autre', self.declaration).attendus, {})

    def test_carte_conservee(self):
        rust = self.c.temoin['r22']
        self.assertEqual(rust['corps']['tiles'], [])
        courant = self.c.attendus['r22']
        self.assertTrue(courant['tiles'])
        self.assertEqual(courant['tiles'], self.c.attendus['r17']['tiles'])
        c = {**rust, 'corps': {**rust['corps'], **courant}}
        del c['texte']
        a, b = self.c.ajuster('r22', rust, c)
        self.assertEqual(a, b)
        self.assertFalse(self.c.defauts)
        self.assertTrue(c['corps']['tiles'])  # pas de modification du relevé
        self.assertTrue(any('inutilisée' in s for s in self.c.bilan()))

    def test_obstacle_au_renommage(self):
        controle = banc.CouvertureVbs('vbs_routes', self.declaration)
        doc = {'vbs/base_cache.tmp': {'dossier': True}, 'vbs/base_cache.json': None}
        self.assertEqual(controle.fichiers(23, doc), {'vbs/base_cache.json': {'dossier': True}})
        self.assertEqual(controle.fichiers(25, {'vbs/base_cache.tmp': None}), {'vbs/base_cache.json': None})
        self.assertEqual(controle.fichiers(27, doc), doc)
        self.assertEqual(self.c.fichiers(23, doc), doc)
        self.assertFalse(controle.defauts)
        controle.fichiers(23, {})
        self.assertTrue(controle.defauts)

    def test_obstacle_du_tunnel(self):
        obstacles = json.loads(banc.ECARTS_C.read_text())['obstacles']
        controle = banc.CouvertureVbs('vpn', self.declaration, obstacles)
        avant = {'wg/peers.tmp': {'dossier': True}}
        self.assertEqual(controle.fichiers(28, avant), {'wg/peers.conf': {'dossier': True}})
        self.assertEqual(controle.fichiers(29, avant), avant)
        self.assertTrue(any('inutilisée' in s for s in controle.bilan()))
        self.assertEqual(controle.fichiers(32, {'wg/peers.tmp': None}), {'wg/peers.conf': None})
        self.assertEqual(controle.bilan(), [])
        self.assertEqual(banc.CouvertureVbs('vpn', self.declaration).fichiers(28, avant), avant)

    def test_tuile_en_trop(self):
        rust = self.c.temoin['r22']
        courant = self.c.attendus['r22']
        tuiles = courant['tiles']
        c = {**rust, 'corps': {**rust['corps'], **courant, 'tiles': tuiles + tuiles[:1]}}
        self.c.ajuster('r22', rust, c)
        self.assertTrue(self.c.defauts)

    def test_rust_modifie(self):
        c = {**self.c.temoin['r22'], 'corps': self.c.attendus['r22']}
        self.c.ajuster('r22', c, c)
        self.assertTrue(self.c.defauts)

    def test_appel_et_base(self):
        for cle, champ in (('fichiers_hubs', 'appels'), ('bases:apres', 'vbs_coverage')):
            a = self.c.temoin[cle]
            b = {**a, champ: self.c.attendus[champ]}
            self.assertEqual(self.c.ajuster(cle, a, b), (a, a))
            self.assertFalse(self.c.defauts)
        b = {**a, 'vbs_coverage': []}
        self.c.ajuster('bases:apres', a, b)
        self.assertTrue(self.c.defauts)


class LignesAjoutees(unittest.TestCase):
    def test_alerte_de_distance(self):
        rg = {'ecarts_c_lignes_ajoutees': json.loads(banc.ECARTS_C.read_text(encoding='utf-8'))['lignes_ajoutees']}
        e = rg['ecarts_c_lignes_ajoutees'][0]
        rust = {'rover_events': [], 'rover_devices': [json.dumps({'id': i, 'event_seq': 10}) for i in ('dev1', 'dev2')]}
        out, fautes = banc.ecart_c_lignes_ajoutees(rg, rust)
        self.assertEqual(fautes, [])
        self.assertEqual([json.loads(l) for l in out['rover_events']], [e['ligne']])
        self.assertEqual({x['id']: x['event_seq'] for x in map(json.loads, out['rover_devices'])}, {'dev1': 11, 'dev2': 10})
        self.assertEqual(rust['rover_events'], [])
        self.assertTrue(banc.ecart_c_lignes_ajoutees(rg, out)[1])
        self.assertEqual(banc.ecart_c_lignes_ajoutees({}, rust), (rust, []))


class Commandes(unittest.TestCase):
    """Rubrique « commandes » : code de sortie de hubctl voulu autre, vérifié des deux côtés."""

    NOM = 'check : caster injoignable'
    TEXTE = {'stdout': 'base de données : OK (1 comptes)\ncaster : ERREUR x\n', 'stderr': ''}

    def setUp(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'hubctl_caster_absent')

    def juger(self, rust, c, nom=NOM, **autre):
        a, b = dict(self.TEXTE, code=rust), dict(self.TEXTE, code=c, **autre)
        b, faux, _ = banc.ecart_c_commande(a, b, {'nom': nom}, self.rg)
        return faux + banc.ecarts(a, b)

    def test_codes_exacts(self):
        self.assertEqual(self.juger(0, 1), [])
        for rust, c in ((0, 0), (1, 1), (0, 2), (1, 0)):
            self.assertTrue(self.juger(rust, c), (rust, c))
        self.assertTrue(self.juger(0, 1, nom='caster-sync : caster injoignable (fichiers écrits, rechargement refusé)'))

    def test_textes_toujours_compares(self):
        self.assertTrue(self.juger(0, 1, stdout='caster : panne\n'))
        self.assertTrue(self.juger(0, 1, stderr='x'))

    def test_autre_scenario(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'hubctl_comptes')
        self.assertTrue(self.juger(0, 1))

    def test_declarations_du_depot(self):
        entrees = banc.regles()['ecarts_c_commandes_tous']
        self.assertEqual(sorted(n for e in entrees for n in e['commandes']),
                         ['check : /net absent (HTTP 404)', 'check : caster injoignable',
                          "check : mauvais mot de passe de l'API du caster (HTTP 401)"])
        for e in entrees:
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('commit'), e)
            for s in e['scenarios']:
                scen = dict(json.loads((banc.SCENARIOS / f'{s}.json').read_text()), nom=s)
                rg = banc.ecarts_c_du_scenario(banc.regles(), s)
                self.assertEqual(banc.ecart_c_commandes_controle(scen, rg), [])
                # contre-épreuves : commande absente, en double, codes égaux, nommée deux fois
                self.assertTrue(banc.ecart_c_commandes_controle(dict(scen, requetes=[]), rg))
                self.assertTrue(banc.ecart_c_commandes_controle(dict(scen, requetes=scen['requetes'] * 2), rg))
                self.assertTrue(banc.ecart_c_commandes_controle(scen, {'ecarts_c_commandes': [dict(e, c=0)]}))
                self.assertTrue(banc.ecart_c_commandes_controle(scen, {'ecarts_c_commandes': [e, e]}))


class LiaisonStation(unittest.TestCase):
    def test_decision_et_motifs(self):
        e = next(e for e in json.loads(banc.ECARTS_C.read_text())['requetes'] if e.get('contrat') == 'liaison')
        req = {'nom': 'liste finale', 'methode': 'GET', 'chemin': '/api/v1/pairing'}
        avant = {'peer_ip': '127.0.0.1', 'state': 'pending', 'proposed': ['EXIST1'],
                 'auto_checks': {'reasons': [banc.MOTIF_OCCUPE, 'exclusion', 'zone']}}
        a = {'statut': 200, 'corps': {'requests': [avant]}}
        attendu, erreurs = banc.ecart_c_contrat(e, req, a)
        self.assertFalse(erreurs)
        d = attendu['corps']['requests'][0]
        self.assertEqual((d['peer_ip'], d['wait'], d['existing_base']), ('127.0.0.x', False, 'active'))
        self.assertEqual(d['existing_bases'], [{'mountpoint': 'EXIST1', 'state': 'active', 'available': True, 'linked': False}])
        self.assertEqual(d['suggested_mountpoints'], ['EXIST1-2'])
        self.assertEqual(d['auto_checks']['reasons'], ['exclusion', 'zone', 'plafond par adresse atteint (2 en 24 h)'])
        self.assertEqual(len(avant['auto_checks']['reasons']), 3)
        r = banc.reference_liaison(json.loads(json.dumps(avant)))
        self.assertIs(r['attente_longue'], False)
        self.assertEqual(r['auto_checks'], d['auto_checks'])
        avant['auto_checks']['reasons'].pop(0)
        self.assertTrue(banc.ecart_c_contrat(e, req, a)[1])


if __name__ == '__main__':
    unittest.main(verbosity=1)
