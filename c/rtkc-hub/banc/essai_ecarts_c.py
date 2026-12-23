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

    def test_entrees_documentees(self):
        ec = json.loads(banc.ECARTS_C.read_text())
        tables = [x for v in ec['tables'].values() for x in (v if isinstance(v, list) else [v])]
        for e in tables + ec['champs'] + ec['reponses'] + banc.entrees_journaux_c(ec['journaux']):
            self.assertTrue(e.get('raison') and e.get('commit'), e)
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
                          "INSERT INTO settings (key, value) VALUES ('bases:table_sources', '{\"relayees\": true, \"fermer_alertes\": false}')"])
        cond = self.rg['ecarts_voulus']['base_rules']
        self.assertEqual(cond, "code IN ('muette', 'deplacee') AND updated_by IS NULL")
        # Minimum du serveur de l'adoption PPP (propre au C) : sa seule clé est déclarée dans settings.
        self.assertIn("key = 'ppp:adoption_min_n'", self.rg['ecarts_voulus']['settings'])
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

    def test_requetes_du_fichier_existent(self):
        # Chaque requête déclarée existe, une fois, dans chacun de ses scénarios ; aucun scénario inconnu.
        self.assertEqual(banc.ecarts_c_scenarios_inconnus(self.rg), [])
        for e in self.rg['ecarts_c_requetes_tous']:
            for s in e['scenarios']:
                scen = json.loads((banc.SCENARIOS / f'{s}.json').read_text())
                rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), s)
                self.assertEqual(banc.ecart_c_requetes_controle(scen, rg), [], (s, e['requetes']))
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
        for v in (161, 165, 181, 182, 183, 184, 185):
            self.assertTrue(any(c.startswith(f'version = {v} AND') for c in conds), v)
        self.assertFalse(any(c.startswith('version = 164 AND') for c in conds))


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


if __name__ == '__main__':
    unittest.main(verbosity=1)
