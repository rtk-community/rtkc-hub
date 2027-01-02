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
    ne sont mis de côté que sur la route, la requête et les valeurs déclarées ;
  - l'assistant IA : la référence est réécrite comme le C doit écrire (consigne et résumé envoyés au
    fournisseur, journal lu par un lecteur, réponse vide), et tout le reste demeure comparé : l'ancienne
    forme, un texte rendu à un lecteur, un autre champ ou un jeton de trop restent des écarts ; les
    colonnes en plus du C ne sont retirées qu'avec leur valeur attendue, l'empreinte étant recalculée
    sur le résumé vraiment reçu.

    python3 -I banc/essai_ecarts_c.py        (aussi : make banc-controle)
"""
import gzip
import json
import re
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


class OrdreIndifferent(unittest.TestCase):
    def normaliser(self, noms, ordre):
        corps = json.dumps({'type': 'FeatureCollection', 'features': [{'m': n} for n in noms]}).encode()
        r = {'statut': 200, 'entetes': [('content-type', 'application/json')], 'corps': corps}
        return banc.normaliser_reponse(r, {}, {'ordre_indifferent': ordre} if ordre else {}, banc.regles())

    def test_champ_nomme(self):
        self.assertNotEqual(self.normaliser(['LOC1', 'LOC2'], None), self.normaliser(['LOC2', 'LOC1'], None))
        self.assertEqual(self.normaliser(['LOC1', 'LOC2'], 'features'), self.normaliser(['LOC2', 'LOC1'], 'features'))
        self.assertNotEqual(self.normaliser(['LOC1', 'LOC1'], 'features'), self.normaliser(['LOC1', 'LOC2'], 'features'))
        # La référence figée garde l'ordre du jour du gel : même traitement au moment de comparer.
        figee = self.normaliser(['LOC2', 'LOC1'], None)
        self.assertEqual(banc.sans_ordre(figee, {'ordre_indifferent': 'features'}),
                         self.normaliser(['LOC1', 'LOC2'], 'features'))
        rg = banc.regles()
        self.assertEqual(banc.ordre_declare(rg, 'suivi_rovers', 'carte des rovers', {})['ordre_indifferent'], 'features')
        self.assertEqual(banc.ordre_declare(rg, 'rovers', 'carte des rovers', {}), {})


class VersionsStation(unittest.TestCase):
    def test_preuve_http_exacte_et_a_sa_place(self):
        v = banc.versions_station
        piece = {'signature': 'essai'}
        manifeste = {'arch': 'aarch64-musl', 'project': piece}
        attendu = {'1.2.3': piece}

        def relire(**corps):
            reponse = {'statut': 200, 'corps': json.dumps(corps, separators=(',', ':')).encode()}
            return json.loads(v.controle_http(21, reponse, attendu)['corps'])

        self.assertEqual(relire(manifest=manifeste), {'manifest': {'arch': 'aarch64-musl'}})
        with self.assertRaises(ValueError):
            relire(manifest={'arch': 'aarch64-musl'}, project=piece)
        with self.assertRaises(ValueError):
            relire(manifest={'arch': 'aarch64-musl'})
        with self.assertRaises(ValueError):
            relire(manifest={**manifeste, 'project': {'signature': 'différente'}})
        with self.assertRaises(ValueError):
            relire(manifest=manifeste, project=piece)

    def test_preuve_sql_de_la_bonne_version(self):
        v = banc.versions_station
        piece = {'signature': 'essai'}
        attendu = {'1.2.3': piece}
        ligne = {'version': '1.2.3', 'manifest': {'arch': 'aarch64-musl', 'project': piece}}
        with self.assertRaises(ValueError):
            v.controle_sql([dict(ligne, version='1.2.4')], attendu)
        with self.assertRaises(ValueError):
            v.controle_sql([dict(ligne, manifest={'project': {'signature': 'autre'}})], attendu)
        v.controle_sql([ligne], attendu)
        self.assertEqual(ligne['manifest'], {'arch': 'aarch64-musl'})
        with self.assertRaises(ValueError):
            v.controle_sql([ligne], attendu)

    def test_traduction_sans_modifier_la_reference(self):
        v = banc.versions_station
        ancien = rep(releases=[{'edition': 'master', 'arch': 'x86_64-musl', 'notes': 'master'}])
        neuf = v.reference(25, ancien)
        self.assertEqual(ancien['corps']['releases'][0]['edition'], 'master')
        self.assertEqual(neuf, rep(receiver_firmware=False, releases=[
            {'edition': 'station', 'arch': 'x86_64-musl', 'official': True, 'notes': 'master'}]))
        self.assertEqual(v.reference(15, ancien), ancien)
        self.assertNotIn('preuves_versions', banc.regles_scenario(banc.regles(), {'nom': 'autre'}))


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

    def test_requete_brute(self):
        for brut in ('GET /health HTTP/1.0\r\n\r\n', 'GET http://127.0.0.1/health HTTP/1.1\r\nHost: x\r\n\r\n',
                     'GET /health HTTP/1.1\nHost: x\n\n'):
            r = rep(poller=True, db=True)
            self.assertEqual(len(banc.ecart_c_champs(r, {'brut': brut}, self.rg)), 1, brut)
            self.assertEqual(r['corps'], {'db': True})
        r = rep(poller=False)  # tâches de fond arrêtées : reste un écart
        self.assertEqual(banc.ecart_c_champs(r, {'chemin': '/health'}, self.rg), [])
        for brut in ('POST /health HTTP/1.1\r\n\r\n', 'GET /autre HTTP/1.1\r\n\r\n', 'illisible'):
            r = rep(poller=True)
            self.assertEqual(banc.ecart_c_champs(r, {'brut': brut}, self.rg), [], brut)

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

    def test_avis_des_leves_bornes_a_leur_requete(self):
        """Avis d'adoption des levés : chaque valeur sur sa base, et la liste vide pour les trois listes sans levé
        calculé ; un avis disparu, ou celui d'un levé sur une autre base, reste un écart."""
        vus = {('LYON1', '101'), ('PARIS2', '102'), ('NICE3', '107')}
        vides = {('VIEUX', 'liste : repère inconnu'), ('INCONNU', 'liste : base inconnue'), ('LYON1', 'liste finale LYON1')}
        valeurs = [e['valeur'] for e in self.rg['ecarts_c_champs'] if e['pointeur'] == '/adoption_checks']
        self.assertEqual(sorted(k for v in valeurs for k in v), ['101', '102', '107'])
        self.assertEqual(len(valeurs), 4)
        for base in ('LYON1', 'PARIS2', 'NICE3', 'VIEUX', 'INCONNU', 'AUTRE'):
            for nom in ('liste : propriétaire de la base', *(n for b, n in vides if b == base)):
                for valeur in valeurs:
                    req = {'nom': nom, 'methode': 'GET', 'chemin': f'/api/v1/bases/{base}/surveys'}
                    voulu = (base, next(iter(valeur))) in vus if valeur else (base, nom) in vides
                    dits = banc.ecart_c_champs(rep(surveys=[], adoption_checks=valeur), req, self.rg)
                    self.assertEqual(bool(dits), voulu, (base, nom, valeur))

    def test_champ_dans_une_liste(self):
        """Pointeur à plusieurs niveaux : seul l'élément désigné perd le champ, et seulement s'il a la valeur déclarée."""
        rg = {'ecarts_c_champs': [{'methode': 'GET', 'chemin': '^/p$', 'pointeur': '/l/1/a', 'valeur': {'n': 1}, 'commit': 'x'}]}
        req = {'methode': 'GET', 'chemin': '/p'}

        def rep(*valeurs):
            corps = {'l': [{'a': v, 'b': 0} for v in valeurs]}
            return {'statut': 200, 'corps': corps, 'texte': json.dumps(corps, separators=(',', ':'))}
        r = rep(None, {'n': 1})
        self.assertEqual(len(banc.ecart_c_champs(r, req, rg)), 1)
        self.assertEqual(r['corps'], {'l': [{'a': None, 'b': 0}, {'b': 0}]})
        self.assertEqual(json.loads(r['texte']), r['corps'])
        for autre in (rep({'n': 1}), rep({'n': 1}, {'n': 2}), {'statut': 200, 'corps': {'l': 3}}, {'statut': 200, 'corps': {}}):
            avant = json.dumps(autre)
            self.assertEqual(banc.ecart_c_champs(autre, req, rg), [])
            self.assertEqual(json.dumps(autre), avant)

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

    def test_notifications_regroupees(self):
        rg = banc.regles()
        for e in rg['ecarts_c_notifications_tous']:
            self.assertTrue(e['raison'] and e['decision'] and e['commit'] and e['messages'])
        # Toutes les entrées qui valent pour le scénario de la première s'appliquent ensemble.
        scenario = rg['ecarts_c_notifications_tous'][0]['scenarios'][0]
        e = dict(scenarios=[scenario], messages=[m for x in rg['ecarts_c_notifications_tous']
                                                  if scenario in x['scenarios'] for m in x['messages']])
        recues = [json.dumps(dict(chemin=m['chemin'], corps=dict(text=m['rust'], message=m['rust'].split(' : ', 1)[-1])))
                  for m in e['messages']]
        autre = json.dumps(dict(chemin='/global', corps=dict(message='autre', text='autre')))
        attendues, dits = banc.ecart_c_notifications(rg, e['scenarios'][0], recues + [autre])
        gardees = [json.loads(x)['corps']['message'] for x in attendues]
        self.assertEqual((sorted(gardees), dits), (sorted(['autre'] + [m['c'] for m in e['messages'] if m['c']]), []))
        # Un message absent ou répété reste un écart, un autre scénario reste comparé tel quel.
        self.assertEqual(len(banc.ecart_c_notifications(rg, e['scenarios'][0], recues[1:])[1]), 1)
        self.assertEqual(len(banc.ecart_c_notifications(rg, e['scenarios'][0], recues + recues[:1])[1]), 1)
        self.assertEqual(banc.ecart_c_notifications(rg, 'collecte', [autre]), ([json.dumps(json.loads(autre), sort_keys=True)], []))

    def test_entrees_documentees(self):
        ec = json.loads(banc.ECARTS_C.read_text())
        tables = [x for v in ec['tables'].values() for x in (v if isinstance(v, list) else [v])]
        for e in tables + ec['champs'] + ec['reponses'] + banc.entrees_journaux_c(ec['journaux']):
            self.assertTrue(e.get('raison') and e.get('commit'), e)
        versions = ec['versions_station']
        self.assertEqual(versions['scenarios'], ['mises_a_jour'])
        for cle in ('raison', 'commit', 'decision'):
            self.assertTrue(versions[cle].strip(), cle)
        duree = ec['duree_surveillance']
        for cle in ('raison', 'commit', 'decision'):
            self.assertIsInstance(duree.get(cle), str)
            self.assertTrue(duree[cle].strip(), cle)
        self.assertEqual(duree['scenarios'], ['surveillance_vbs'])
        for e in ec.get('requetes', []):
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('scenarios') and e.get('requetes'), e)
        for e in ec.get('ordres', []):
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('commit') and e.get('champ')
                            and e.get('scenarios') and e.get('requetes'), e)
        for e in ec.get('sql_avant_c', []):
            self.assertTrue(e.get('sql') and e.get('raison') and e.get('decision') and e.get('commit'), e)
        for e in ec.get('corps_c', []):
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('scenarios') and e.get('requetes')
                            and isinstance(e.get('json'), dict) and e['json'], e)
        for e in ec.get('scores', []):
            self.assertTrue(e.get('raison') and e.get('commit') and e.get('chemins') and e.get('ajoutees'), e)
        for k in ('empreintes_migrations', 'colonnes_retirees', 'colonnes_par_defaut', 'contexte_ia', 'elements', 'valeurs'):
            self.assertTrue(ec.get(k), k)
            for e in ec[k]:
                self.assertTrue(e.get('raison') and e.get('commit'), e)
        for k in ('contexte_ia_textes', 'colonnes_ajoutees', 'valeurs_base'):
            self.assertTrue(ec.get(k), k)
            for e in ec[k]:
                self.assertTrue(e.get('raison') and e.get('commit') and e.get('scenarios'), e)

    def test_repere_reference(self):
        e = self.rg['ecart_c_repere']
        self.assertTrue(e.get('raison') and e.get('decision') and e.get('commit'), e)
        vide = {'ref_epoch': None, 'ref_vx': None, 'ref_vy': None, 'ref_vz': None}
        b = lambda repere, x, **k: {'arp_height_m': None, 'mountpoint': 'A', 'ref_frame': repere, 'ref_point': 'arp',  # noqa: E731
                                    'ref_source': None, 'ref_x': x, 'ref_y': x, **k}
        ecrire = lambda v: json.dumps(v, sort_keys=True, separators=(',', ':'))  # noqa: E731
        for rust, bon, faux in ((None, 'ETRF2000', None), (None, 'ETRF2000', 'ITRF2020'), ('ITRF2020', 'ITRF2020', 'ETRF2000')):
            ref = banc.ecart_c_repere_base(self.rg, {'bases': [json.dumps(b(rust, 1.5), sort_keys=True)]})
            c = lambda r, **k: {'bases': [json.dumps(b(r, 1.5, **{**vide, **k}), sort_keys=True)]}  # noqa: E731
            self.assertEqual(banc.comparer_bases(ref, c(bon)), [])
            for autre in (c(faux), c(bon, ref_epoch=2020.0), c(bon, ref_vz=0.0), {'bases': [json.dumps(b(bon, 1.5), sort_keys=True)]}):
                self.assertTrue(banc.comparer_bases(ref, autre))
            corps = {'items': [b(rust, 1.5)], 'total': 1}
            a, n = banc.ecart_c_repere_reponse(self.rg, {'statut': 200, 'corps': corps, 'texte': ecrire(corps)})
            attendu = {'items': [b(bon, 1.5, **vide)], 'total': 1}
            self.assertEqual((n, a['corps'], a['texte']), (1, attendu, ecrire(attendu)))
        # sans position : aucun repère ; réponse sans fiche de base : intacte
        ref = banc.ecart_c_repere_base(self.rg, {'bases': [json.dumps(b(None, None), sort_keys=True)]})
        self.assertEqual(banc.comparer_bases(ref, {'bases': [json.dumps(b(None, None, **vide), sort_keys=True)]}), [])
        corps = b(None, None)
        a, _ = banc.ecart_c_repere_reponse(self.rg, {'statut': 200, 'corps': corps, 'texte': ecrire(corps)})
        self.assertEqual(a['texte'], ecrire(b(None, None, **vide)))
        appel = lambda x: [{'corps': {'messages': [{'content': 'Résumé :' + ecrire({'base': x})}]}}]  # noqa: E731
        self.assertEqual(banc.ecart_c_repere_contexte(self.rg, appel(b(None, 1.5))), appel(b('ETRF2000', 1.5, **vide)))
        autre = {'statut': 200, 'corps': {'ref_frame': None}, 'texte': '{"ref_frame":null}'}
        self.assertEqual(banc.ecart_c_repere_reponse(self.rg, autre), (autre, 0))

    def test_scenario_inconnu(self):
        self.assertEqual(banc.ecarts_c_scenarios_inconnus(self.rg), [])
        for k in ('contexte_ia_textes', 'colonnes_ajoutees', 'valeurs_base'):
            rg = dict(self.rg, **{f'ecarts_c_{k}_tous': [{'scenarios': ['ia_absent']}]})
            self.assertEqual(len(banc.ecarts_c_scenarios_inconnus(rg)), 1, k)

    def test_environnement_c_pour_le_c_seulement(self):
        # Interrupteur d'une fonction éteinte d'origine chez le C : ses scénarios nommés, jamais le Rust ni les autres.
        for e in json.loads(banc.ECARTS_C.read_text(encoding='utf-8'))['environnement_c']:
            self.assertTrue(e.get('raison') and e.get('decision') and e.get('scenarios') and e.get('variables'), e)
        for nom in ('decipede_equipe', 'decipede_equipe_url', 'decipede_equipe_sans_adresse', 'decipede_firmware'):
            rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), nom)
            self.assertEqual(banc.ecart_c_environnement(rg, 'c'), {'HUB_DECIPEDE': 'on'})
            self.assertEqual(banc.ecart_c_environnement(rg, 'rust'), {})
        self.assertEqual(banc.ecart_c_environnement(banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'rovers'), 'c'), {})
        self.assertEqual(banc.ecart_c_environnement(None, 'c'), {})
        rg = dict(self.rg, ecarts_c_environnement_tous=[{'scenarios': ['absent']}])
        self.assertEqual(len(banc.ecarts_c_scenarios_inconnus(rg)), 1)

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
        # L'inscription sans compte, fermée d'origine dans le C, est ouverte pour la comparaison.
        self.assertEqual(banc.ecart_c_sql_avant(self.rg, 'c'),
                         ["INSERT INTO settings (key, value, updated_at) VALUES ('bases:inscription_libre', '{\"enabled\": true}', now())",
                          "INSERT INTO base_rules (code, enabled) VALUES ('deplacee', true)",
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

    def test_lignes_caster_verifiees(self):
        # Inscription : la base en observation dans la table NTRIP, contre la référence figée du Rust.
        rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'inscription')
        self.assertTrue(rg['ecarts_c_lignes_caster'])
        self.assertTrue(all(e.get('raison') and e.get('commit') for e in rg['ecarts_c_lignes_caster']))
        ref = Path(banc.__file__).resolve().parents[1] / 'tests/reference-rust/banc/scenarios/inscription.json.gz'
        rust = json.loads(gzip.decompress(ref.read_bytes()))['releves']['caster_fichiers']
        attendu, fautes = banc.ecart_c_lignes_caster(rg, rust)
        self.assertEqual(fautes, [])
        change = [(a, b) for a, b in zip(rust['sourcetable.dat'].split('\n'), attendu['sourcetable.dat'].split('\n'), strict=True)
                  if a != b]
        self.assertEqual([b for _, b in change],
                         [f'STR;NEUVE{i};Observation;RTCM 3.3;;2;GPS+GLO+GAL+BDS;RTKC-HUB;;0.0000;0.0000;0;0;RtkcHub;none;B;N;;no-near'
                          for i in (1, 2)])
        # Rien d'autre ne change ; une ligne absente du Rust ou en double est un écart ; ailleurs, rien.
        self.assertEqual(dict(attendu, **{'sourcetable.dat': None}), dict(rust, **{'sourcetable.dat': None}))
        self.assertEqual(len(banc.ecart_c_lignes_caster(rg, attendu)[1]), 2)
        double = {'sourcetable.dat': rust['sourcetable.dat'] + change[0][0] + '\n'}
        self.assertEqual(len(banc.ecart_c_lignes_caster(rg, double)[1]), 1)
        self.assertEqual(len(banc.ecart_c_lignes_caster(rg, {'sourcetable.dat': None})[1]), 2)
        self.assertEqual(banc.ecarts_c_du_scenario(rg, 'inspection')['ecarts_c_lignes_caster'], [])
        self.assertEqual(banc.ecart_c_lignes_caster(rg, rust), (rust, []))
        rg['ecarts_c_lignes_caster_tous'] = [{'scenarios': ['inconnu']}]
        self.assertEqual(len(banc.ecarts_c_scenarios_inconnus(rg)), 1)

    def test_nom_archive_a_l_inscription(self):
        # Le message d'un nom gardé par une base archivée est celui d'un nom pris ; tout autre texte reste un écart.
        rg = banc.ecarts_c_du_scenario(json.loads(json.dumps(self.rg)), 'inscription')
        e = banc.ecart_c_requete({'nom': "nom d'une base archivée (clé primaire)"}, 0, rg)
        rust = {'statut': 409, 'corps': {'code': 'conflict', 'error': 'existe déjà'}}
        a, fautes = banc.ecart_c_remplacer(e, rust)
        self.assertEqual(fautes, [])
        self.assertEqual(a, {'statut': 409, 'corps': {'code': 'conflict', 'error': 'ce mountpoint est déjà pris'}})
        self.assertEqual(len(banc.ecart_c_remplacer(e, a)[1]), 1)

    def test_cadre_vbs_verifie(self):
        rg = {'ecarts_c_cadre_vbs': json.loads(banc.ECARTS_C.read_text(encoding='utf-8'))['cadre_vbs']}
        self.assertTrue(all(e.get('raison') and e.get('commit') for e in rg['ecarts_c_cadre_vbs']))
        nom, xyz = 'vbs/coordinates.json', {'x_m': 1.5, 'y_m': 2.5, 'z_m': 3.5}
        ecrit = lambda s: {nom: json.dumps({'sources': s}, sort_keys=True, indent=2) + '\n', 'autre': 'x'}  # noqa: E731
        rust = ecrit({'W_DECL': xyz, 'W_OK': dict(xyz, reference_frame='ITRF2020')})
        attendu = ecrit({'W_DECL': dict(xyz, reference_frame='ETRF2000'), 'W_OK': dict(xyz, reference_frame='ITRF2020')})
        self.assertEqual(banc.ecart_c_cadre_vbs(rg, 'surveillance_vbs', rust), (attendu, []))
        self.assertEqual(banc.ecart_c_cadre_vbs(rg, 'vbs_decide', rust), (rust, []))
        # Une autre base sans repère, ou plus aucune : déclaration à revoir.
        for faux in (ecrit({'W_DECL': xyz, 'W_OK': xyz}), attendu, {nom: None}):
            self.assertEqual(len(banc.ecart_c_cadre_vbs(rg, 'surveillance_vbs', faux)[1]), 1)
        a = {'texte': '…', 'corps': {'files': {'coordinates': {'bytes': 565}}}}
        b, dits = banc.ecart_c_cadre_vbs_taille(rg, 'vbs_routes', 'état après import', a)
        self.assertEqual((b['corps']['files']['coordinates']['bytes'], len(dits)), (565 + 2 * 35, 1))
        self.assertEqual(banc.ecart_c_cadre_vbs_taille(rg, 'vbs_routes', 'autre', a), (a, []))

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


class CorpsDepot(unittest.TestCase):
    """« corps_depot » : le C sert le fichier du dépôt, octet pour octet, rien d'autre."""

    def setUp(self):
        self.entrees = [e for e in json.loads((Path(__file__).parent / 'ecarts_c.json').read_text(encoding='utf-8'))
                        ['requetes'] if 'corps_depot' in e]

    def test_requetes_nommees(self):
        self.assertEqual([(e['scenarios'], e['requetes'], e['corps_depot']) for e in self.entrees],
                         [(['pages_statiques'], ['script des rovers'], 'crates/hub/static/rover-app.js'),
                          (['pages_statiques'], ['liaisons des rovers'], 'crates/hub/static/rover-links.js'),
                          (['pages_statiques'], ['charte', 'Origin étrangère (page publique)'],
                           'crates/charte/charte.css')])

    def test_le_fichier_du_depot_et_lui_seul(self):
        e = self.entrees[0]
        fichier = (banc.ICI.parent.parent.parent / e['corps_depot']).read_bytes().decode('utf-8')
        rust = {'statut': 200, 'entetes': {}, 'corps': 'ancien script\n'}
        a, fautes = banc.ecart_c_corps_depot(e, rust)
        self.assertEqual(fautes, [])
        self.assertEqual(banc.ecarts(a, dict(rust, corps=fichier)), [])
        for autre in ('ancien script\n', fichier + ' ', fichier[:-1], '', 'autre corps'):
            self.assertTrue(banc.ecarts(a, dict(rust, corps=autre)), repr(autre[-20:]))
        self.assertTrue(banc.ecarts(a, {'statut': 404, 'entetes': {}, 'corps': fichier}))
        # la référence du Rust n'est pas modifiée (copie)
        self.assertEqual(rust['corps'], 'ancien script\n')

    def test_declaration_perimee(self):
        for e in self.entrees:
            fichier = (banc.ICI.parent.parent.parent / e['corps_depot']).read_bytes().decode('utf-8')
            self.assertEqual(len(banc.ecart_c_corps_depot(e, {'statut': 200, 'corps': fichier})[1]), 1)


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

    def test_colonne_ajoutee_a_sa_valeur_par_defaut_seulement(self):
        ligne = {'mountpoint': 'CT01', 'rinex_allowed': False}
        ref = {'bases': [json.dumps(ligne, sort_keys=True)]}
        v = lambda **k: {'bases': [json.dumps(dict(ligne, **k), sort_keys=True)]}  # noqa: E731
        self.assertEqual(banc.comparer_bases(self.aj_ref(ref), self.aj(ref, v(enregistrement=True))), [])
        for autre in (v(enregistrement=False), v(enregistrement=None), v(enregistrement=1), v(autre=True)):
            self.assertTrue(banc.comparer_bases(self.aj_ref(ref), self.aj(ref, autre)))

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


class ContexteIATextes(unittest.TestCase):
    """Consigne et textes extérieurs du contexte envoyé au fournisseur d'IA (contexte_ia_textes)."""
    BASE = {'antenna_real': None, 'country': 'FRA', 'decipede': {}, 'identifier': 'Nom', 'mountpoint': 'A', 'network_name': ''}
    RAPPORTS = [{'code': 'b', 'count_24h': 2, 'message': 'x', 'origin': 'hub'}, {'code': 'a', 'count_24h': 1, 'message': 'y'},
                {'code': 'a', 'count_24h': 1, 'message': 'z'}]

    def setUp(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'ia_demander')
        self.e = self.rg['ecarts_c_contexte_ia_textes'][0]

    def appel(self, consigne='rust', **ctx):
        return {'chemin': '/v1/messages', 'corps': {
            'max_tokens': 2000, 'model': 'm', 'system': f'Avant. {self.e["consigne"][consigne]} Après.',
            'messages': [{'role': 'user', 'content': self.e['debut'] + serde(ctx) + self.e['fin'] + ' : x'}]}}

    def rust(self):
        return [self.appel(base=dict(self.BASE), error_reports_24h=[dict(x) for x in self.RAPPORTS], z=1), self.appel(z=2)]

    def c(self):
        base = {'antenna_real': None, 'mountpoint': 'A',
                'texte_exterieur': {'country': 'FRA', 'decipede': {}, 'identifier': 'Nom', 'network_name': ''}}
        return [self.appel('c', base=base, z=1, error_reports_24h=[
            {'count_24h': 2, 'texte_exterieur': {'code': 'a'}}, {'count_24h': 2, 'texte_exterieur': {'code': 'b'}}]),
            self.appel('c', z=2)]

    def test_reference_reecrite_exactement(self):
        avant = self.rust()
        neuf, fautes = banc.ecart_c_contexte_ia_textes(avant, self.rg)
        self.assertEqual((neuf, fautes), (self.c(), []))
        self.assertEqual(avant, self.rust())  # la référence elle-même ne change pas

    def test_tout_autre_changement_reste_un_ecart(self):
        neuf, _ = banc.ecart_c_contexte_ia_textes(self.rust(), self.rg)
        for faux in (self.rust(),  # le C revenu à l'ancienne forme
                     [self.appel('c', base=dict(self.BASE), error_reports_24h=[], z=1), self.appel('c', z=2)],
                     [self.c()[0], self.appel('c', z=3)], [self.c()[0], dict(self.c()[1], chemin='/v2')], self.c()[:1]):
            self.assertTrue(banc.ecarts(neuf, faux) or len(neuf) != len(faux))

    def test_reference_inattendue(self):
        for r in ([self.appel('c', z=1)], ['x'], [{'corps': {'system': self.e['consigne']['rust'], 'messages': []}}]):
            neuf, fautes = banc.ecart_c_contexte_ia_textes(r, self.rg)
            self.assertEqual(neuf, r)
            self.assertTrue(any('consigne ou contexte inattendu' in x for x in fautes))
        r = self.rust()
        r[1]['corps']['messages'][0]['content'] = r[1]['corps']['messages'][0]['content'].replace('"z":2', '"z": 2')
        self.assertTrue(banc.ecart_c_contexte_ia_textes(r, self.rg)[1])  # texte pas écrit comme serde_json

    def test_declaration_sans_effet(self):
        r = self.rust()
        r[0] = self.appel(base=dict(self.BASE, country=None), error_reports_24h=[], z=1)
        neuf, fautes = banc.ecart_c_contexte_ia_textes(r, self.rg)
        self.assertEqual([x.split('»')[0] for x in fautes],
                         ['déclaration sans effet : « base.country ', 'déclaration sans effet : « error_reports_24h '])
        self.assertIn('"country":null', neuf[0]['corps']['messages'][0]['content'])

    def test_scenarios_nommes_seulement(self):
        for nom in ('ia_injoignable', 'agents', 'aide', 'autre'):
            rg = banc.ecarts_c_du_scenario(banc.regles(), nom)
            self.assertEqual(banc.ecart_c_contexte_ia_textes(self.rust(), rg), (self.rust(), []))


class JournalIA(unittest.TestCase):
    """Journal de l'assistant et réponse vide : contrats ia_journal_lecteur et ia_reponse_vide."""
    JOURNAL = {'methode': 'GET', 'chemin': '/api/v1/ai/requests', 'nom': 'journal des demandes',
               'entetes': {'Authorization': 'Bearer ${jeton_l}'}}
    VIDE = {'methode': 'POST', 'chemin': '/api/v1/ai/ask', 'nom': '2 : réponse vide, modèle du budget'}

    def setUp(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'ia_demander')
        # Le journal d'essai n'a que trois demandes : « sans_issue » a son essai à part (test_partie_sans_reponse_lisible).
        for e in self.rg['ecarts_c_requetes']:
            if e.get('contrat') == 'ia_journal_lecteur':
                self.assertEqual(set(e.pop('sans_issue')), {'5', '8'})

    def contrat(self, req, a, rg=None):
        e = banc.ecart_c_requete(req, 0, rg or self.rg)
        self.assertIsNotNone(e)
        return banc.ecart_c_contrat(e, req, a)

    @staticmethod
    def lignes():
        return [{'id': 3, 'status': 'refused', 'question': 'q3', 'answer': None, 'error': 'non', 'cost_eur': None},
                {'id': 2, 'status': 'done', 'question': 'q2', 'answer': '', 'error': None, 'cost_eur': 0.0},
                {'id': 1, 'status': 'done', 'question': 'q1', 'answer': 'r', 'error': None, 'cost_eur': 0.1}]

    def attendu(self):
        nul = {'question': None, 'answer': None, 'error': None}
        etats = ('refused', 'failed', 'done')
        return {'requests': [dict(x, status=s, **nul) for x, s in zip(self.lignes(), etats)], 'text_restricted': True}

    def test_journal_du_lecteur(self):
        r = {'statut': 200, 'corps': {'requests': self.lignes()}}
        r['texte'] = serde(r['corps'])
        a, fautes = self.contrat(self.JOURNAL, r)
        self.assertEqual((a['corps'], a['texte'], fautes), (self.attendu(), serde(self.attendu()), []))
        self.assertEqual(r['corps'], {'requests': self.lignes()})
        # Un texte rendu au lecteur, une ligne de moins, un coût changé : toujours des écarts.
        for change in (lambda c: c['requests'][2].update(question='q1'), lambda c: c['requests'].pop(),
                       lambda c: c['requests'][2].update(cost_eur=0.2), lambda c: c.pop('text_restricted'),
                       lambda c: c['requests'][1].update(status='done')):
            c = self.attendu()
            change(c)
            self.assertTrue(banc.ecarts(a, dict(a, corps=c)))

    def test_journal_reference_inattendue(self):
        bon = {'statut': 200, 'corps': {'requests': self.lignes()}}
        operateur = dict(self.JOURNAL, entetes={'Authorization': 'Bearer ${jeton_o}'})
        deux = self.lignes()
        deux[2]['answer'] = ''
        for req, r in ((operateur, bon), (dict(self.JOURNAL, chemin='/api/v1/ai/budget'), bon), (self.JOURNAL, dict(bon, statut=403)),
                       (self.JOURNAL, dict(bon, corps={'requests': []})), (self.JOURNAL, dict(bon, corps={'requests': deux})),
                       (self.JOURNAL, dict(bon, corps={'requests': self.lignes()[::2]})), (self.JOURNAL, dict(bon, texte='{}')),
                       (self.JOURNAL, dict(bon, corps={'requests': self.lignes(), 'text_restricted': True}))):
            a, fautes = self.contrat(req, r)
            self.assertEqual(a, r)
            self.assertTrue(fautes)

    def test_partie_sans_reponse_lisible(self):
        """Demande partie sans réponse lisible : coût estimé et « outcome_unknown » attendus sur sa seule ligne."""
        lignes = [dict(x, input_tokens=x['cost_eur'] and 5) for x in self.lignes()]
        lignes.append({'id': 0, 'status': 'failed', 'question': 'q0', 'answer': None, 'error': 'illisible', 'cost_eur': None, 'input_tokens': None})
        r = {'statut': 200, 'corps': {'requests': lignes}}
        e = next(e for e in self.rg['ecarts_c_requetes'] if e.get('contrat') == 'ia_journal_lecteur')
        e['sans_issue'] = {'1': 0.03}
        a, fautes = self.contrat(self.JOURNAL, r)
        self.assertEqual(fautes, [])
        derniere = a['corps']['requests'][-1]
        self.assertEqual((derniere['cost_eur'], derniere['outcome_unknown'], derniere['error']), (0.03, True, None))
        self.assertFalse(any('outcome_unknown' in x for x in a['corps']['requests'][:-1]))
        # Chez le Rust, une demande répondue, ou déjà avec un coût : déclaration périmée.
        for change in ({'status': 'done'}, {'cost_eur': 0.0}, {'input_tokens': 3}):
            faux = {'statut': 200, 'corps': {'requests': lignes[:-1] + [dict(lignes[-1], **change)]}}
            self.assertTrue(self.contrat(self.JOURNAL, faux)[1], change)
        e['sans_issue'] = {'9': 0.03}
        self.assertTrue(self.contrat(self.JOURNAL, r)[1])

    def test_reponse_vide(self):
        corps = {'answer': '', 'cost_eur': 0.0, 'id': 2, 'input_tokens': 9, 'model': 'm', 'output_tokens': 1, 'status': 'done'}
        r = {'statut': 200, 'corps': corps}
        a, fautes = self.contrat(self.VIDE, r)
        self.assertEqual(fautes, [])
        self.assertEqual(a['corps'], {'cost_eur': 0.0, 'error': 'réponse vide du fournisseur d’IA', 'id': 2, 'input_tokens': 9,
                                      'model': 'm', 'output_tokens': 1, 'status': 'failed'})
        # Jetons facturés perdus (défaut corrigé avec cette règle) : un écart.
        sans = {k: v for k, v in a['corps'].items() if k not in ('input_tokens', 'output_tokens', 'cost_eur')}
        self.assertTrue(banc.ecarts(a, dict(a, corps=sans)))
        for autre in (dict(corps, answer='r'), dict(corps, status='failed'), dict(corps, error='x')):
            self.assertTrue(self.contrat(self.VIDE, {'statut': 200, 'corps': autre})[1])
        self.assertTrue(self.contrat(self.VIDE, {'statut': 500, 'corps': corps})[1])

    def test_autres_requetes_comparees(self):
        for nom in ('1 : réponse en trois blocs (tool_use ignoré)', 'budget après les demandes', '3 : HTTP 429 et message'):
            self.assertIsNone(banc.ecart_c_requete({'nom': nom}, 0, self.rg))


class BaseIA(unittest.TestCase):
    """Table ai_requests : colonnes en plus du C vérifiées puis retirées, ligne de la réponse vide."""

    def setUp(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'ia_demander')
        self.e = self.rg['ecarts_c_colonnes_ajoutees'][0]
        # Les lignes d'essai ne sont que trois ou moins ; la colonne « vrai_pour » a son essai à part.
        self.assertEqual(self.e['colonnes'].pop('issue_inconnue'), {'vrai_pour': [5, 8]})

    def test_colonne_vraie_pour_des_lignes_nommees(self):
        self.e['colonnes'] = {'issue_inconnue': {'vrai_pour': [2]}}
        bons = [dict(id=1, issue_inconnue=False), dict(id=2, issue_inconnue=True)]
        base, fautes = self.colonnes(bons, ())
        self.assertEqual((base['ai_requests'], fautes), ([self.ligne(id=1), self.ligne(id=2)], []))
        for faux in ([dict(bons[0], issue_inconnue=True), bons[1]], [bons[0], dict(bons[1], issue_inconnue=False)], bons[:1],
                     [bons[0], dict(bons[1], issue_inconnue=1)], [bons[0], dict(id=2)]):
            self.assertTrue(self.colonnes(faux, ())[1], faux)
        # valeur booléenne : la même pour toutes les lignes
        self.e['colonnes'] = {'issue_inconnue': False}
        self.assertEqual(self.colonnes(bons[:1], ())[1], [])
        self.assertTrue(self.colonnes(bons, ())[1])
        self.assertTrue(self.colonnes([dict(id=1, issue_inconnue=None)], ())[1])

    @staticmethod
    def ligne(**x):
        return json.dumps(x, sort_keys=True, ensure_ascii=False)

    def brut(self, ctx):
        return json.dumps({'messages': [{'content': self.e['debut'] + ctx + self.e['fin'] + ' : q'}]}).encode()

    def colonnes(self, lignes, bruts, rg=None):
        return banc.ecart_c_colonnes_ajoutees(rg or self.rg, {'ai_requests': [self.ligne(**x) for x in lignes]}, bruts)

    def test_empreinte_du_resume_recu(self):
        import hashlib
        h = [hashlib.sha256(x.encode()).hexdigest() for x in ('{"é":1}', '{"b":2}')]
        nul = {'provider': None, 'cost_usd': None}
        bons = [dict(id=1, status='done', context_sha256=h[0], **nul), dict(id=2, status='refused', context_sha256=None, **nul),
                dict(id=10, status='failed', context_sha256=h[1], **nul)]
        bruts = [self.brut('{"é":1}'), self.brut('{"b":2}')]
        base, fautes = self.colonnes(bons, bruts)
        self.assertEqual(fautes, [])
        self.assertEqual(base['ai_requests'], sorted(self.ligne(id=x['id'], status=x['status']) for x in bons))

        def change(i, **k):
            return [dict(x, **k) if j == i else x for j, x in enumerate(bons)]
        for lignes, recus in ((change(0, context_sha256=h[1]), bruts), (change(0, context_sha256=None), bruts),
                              (change(1, context_sha256=h[0]), bruts), (change(0, provider='anthropic'), bruts),
                              (change(2, cost_usd=0.1), bruts), (bons, bruts[::-1]), (bons, bruts[:1]), (bons, bruts + bruts[:1]),
                              ([{'id': 1, 'status': 'done'}], bruts[:1]), ([], [])):
            self.assertTrue(self.colonnes(lignes, recus)[1], (lignes, recus))
        # La colonne fautive reste dans la ligne : la comparaison des bases la montre aussi.
        self.assertIn('anthropic', self.colonnes(change(0, provider='anthropic'), bruts)[0]['ai_requests'][0])

    def test_forme_de_l_empreinte(self):
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'ia_injoignable')
        x = {'id': 1, 'status': 'failed', 'provider': None, 'cost_usd': None, 'issue_inconnue': False}
        self.assertEqual(self.colonnes([dict(x, context_sha256='0a' * 32)], (), rg)[1], [])
        for faux in (None, '', '0A' * 32, '0a' * 31, 12):
            self.assertTrue(self.colonnes([dict(x, context_sha256=faux)], (), rg)[1], faux)
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'agents')
        self.assertTrue(self.colonnes([dict(x, context_sha256='0a' * 32)], (), rg)[1])
        self.assertEqual(self.colonnes([dict(x, context_sha256=None)], (), rg)[1], [])

    def test_ligne_de_la_reponse_vide(self):
        self.rg['ecarts_c_valeurs_base'] = [e for e in self.rg['ecarts_c_valeurs_base'] if e['egal'] == {'id': 2}]
        rust = [dict(id=1, status='done', answer='r', error=None, cost_eur=1), dict(id=2, status='done', answer='', error=None, cost_eur=0)]
        base, fautes = banc.ecart_c_valeurs_base(self.rg, {'ai_requests': [self.ligne(**x) for x in rust]})
        self.assertEqual(fautes, [])
        self.assertEqual([json.loads(x) for x in base['ai_requests'] if '"id": 1' in x], rust[:1])
        self.assertEqual([json.loads(x) for x in base['ai_requests'] if '"id": 2' in x],
                         [dict(id=2, status='failed', answer=None, error='réponse vide du fournisseur d’IA', cost_eur=0)])
        for faux in (rust[:1], rust + rust[1:], [dict(rust[1], answer='r')], [dict(rust[1], status='failed')],
                     [{'id': 2, 'status': 'done', 'answer': ''}]):
            lignes = {'ai_requests': [self.ligne(**x) for x in faux]}
            base, fautes = banc.ecart_c_valeurs_base(self.rg, lignes)
            self.assertEqual((base, len(fautes)), (lignes, 1))

    def test_reglages_d_installation_seulement(self):
        ou = self.rg['ecarts_voulus']['ai_reglages']
        for x in ('id = 1', 'actif IS NULL', 'fournisseur IS NULL', "adresse = ''", "modele = ''", 'cle_scellee IS NULL', "cle_fin = ''",
                  'cle_saisie_le IS NULL', 'limite_demandes = 100', 'plafond_usd = 20', 'par_demande_usd = 1', 'revision = 1'):
            self.assertIn(x, ou.split(' AND '))

    def test_scenarios_nommes_seulement(self):
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'aide')
        lignes = {'ai_requests': [self.ligne(id=2, status='done', answer='', error=None, provider='x')]}
        self.assertEqual(banc.ecart_c_valeurs_base(rg, lignes), (lignes, []))
        self.assertEqual(banc.ecart_c_colonnes_ajoutees(rg, lignes), (lignes, []))


class JetonsRapides(unittest.TestCase):
    """Empreinte rapide des jetons de Station : forme exacte et nombre déclaré, rien d'autre n'est mis de côté."""
    RUST = '$argon2id$v=19$m=19456,t=2,p=1$<sel>$<empreinte>'
    C = RUST.replace('p=1$', 'p=1,data=' + 'aB3+/' * 8 + 'xyz$')

    def passer(self, valeurs, nom='firmwares_fermes'):
        rg = banc.ecarts_c_du_scenario(banc.regles(), nom)
        base = {'station_tokens': [json.dumps({'mountpoint': f'M{i}', 'secret_hash': v}, sort_keys=True) for i, v in enumerate(valeurs)]}
        out, fautes = banc.ecart_c_jetons_rapides(rg, base)
        return [json.loads(x)['secret_hash'] for x in out['station_tokens']], len(fautes)

    def test_forme_et_nombre(self):
        self.assertEqual(self.passer([self.C]), ([self.RUST], 0))
        self.assertEqual(self.passer([self.C, 'x']), ([self.RUST, 'x'], 0))
        self.assertEqual(self.passer([]), ([], 1))
        self.assertEqual(self.passer([self.RUST]), ([self.RUST], 1))
        self.assertEqual(self.passer([self.C, self.C]), ([self.RUST] * 2, 1))
        for faux in (self.C.replace('xyz$', 'xy$'), self.C.replace('t=2', 't=1'), self.C.replace('data', 'keyid'), self.C + '$', None):
            self.assertEqual(self.passer([faux]), ([faux], 1), faux)

    def test_scenarios_nommes_seulement(self):
        self.assertEqual(self.passer([self.C], 'aide'), ([self.C], 0))


class PropositionsIA(unittest.TestCase):
    """Alerte née d'une proposition d'un compte IA : sans base attachée chez le C, rien ne part à la Station."""

    @staticmethod
    def releve(**t):
        return {k: sorted(json.dumps(x, sort_keys=True, ensure_ascii=False) for x in v) for k, v in t.items()}

    def rust(self):
        ev = lambda seq, typ, cle, mp='LOC1': {'mountpoint': mp, 'seq': seq, 'type': typ, 'data': {'alert': cle}}  # noqa: E731
        return dict(
            alerts=[{'key': 'agent:proposal:2', 'mountpoint': 'LOC1', 'data': {'proposal': 2}},
                    {'key': 'agent:proposal:3', 'mountpoint': None, 'data': {'proposal': 3}},
                    {'key': 'essai:1', 'mountpoint': 'LOC1', 'data': None}],
            station_events=[ev(1, 'alert_opened', 'agent:proposal:2'), ev(2, 'alert_opened', 'essai:1'), ev(3, 'alert_closed', 'agent:proposal:2'),
                            ev(4, 'alert_closed', 'essai:1'), ev(4, 'alert_opened', 'essai:2', 'LOC9')],
            station_state=[{'mountpoint': 'LOC1', 'event_seq': 4}, {'mountpoint': 'LOC9', 'event_seq': 4}],
            agent_proposals=[{'id': 3, 'result': {'event_seq': 3}}, {'id': 2, 'result': {'state': 'x'}}],
            moderation_log=[{'action': 'agent_proposal_approved', 'target': '3', 'details': {'result': {'event_seq': 3}}},
                            {'action': 'autre', 'target': '3', 'details': {}}])

    def setUp(self):
        self.rg = banc.ecarts_c_du_scenario(banc.regles(), 'agents')
        self.rg['ecarts_c_propositions_ia'][0]['evenements'] = 2
        self.fermees = self.rg['ecarts_c_propositions_ia'][0].pop('fermees')

    def test_releve_reecrit(self):
        base, fautes = banc.ecart_c_propositions_ia(self.rg, self.releve(**self.rust()))
        self.assertEqual(fautes, [])
        lu = {t: [json.loads(x) for x in v] for t, v in base.items()}
        self.assertEqual([(x['key'], x['mountpoint'], (x['data'] or {}).get('mountpoint', 'rien')) for x in sorted(lu['alerts'], key=lambda x: x['key'])],
                         [('agent:proposal:2', None, 'LOC1'), ('agent:proposal:3', None, None), ('essai:1', 'LOC1', 'rien')])
        self.assertEqual(sorted((x['mountpoint'], x['seq'], x['type'], x['data']['alert']) for x in lu['station_events']),
                         [('LOC1', 1, 'alert_opened', 'essai:1'), ('LOC1', 2, 'alert_closed', 'essai:1'), ('LOC9', 4, 'alert_opened', 'essai:2')])
        self.assertEqual(sorted((x['mountpoint'], x['event_seq']) for x in lu['station_state']), [('LOC1', 2), ('LOC9', 4)])
        self.assertIn({'id': 3, 'result': {'event_seq': 1}}, lu['agent_proposals'])
        self.assertIn({'id': 2, 'result': {'state': 'x'}}, lu['agent_proposals'])
        self.assertIn(1, [x['details'].get('result', {}).get('event_seq') for x in lu['moderation_log']])

    def test_alerte_d_une_proposition_perimee(self):
        """Une seule alerte est attendue fermée, et seulement si sa proposition est « expired » et l'alerte ouverte."""
        self.assertEqual(self.fermees['propositions'], [8])
        self.rg['ecarts_c_propositions_ia'][0]['fermees'] = self.fermees

        def releve(etat='expired', ferme=None, cle='agent:proposal:8'):
            r = self.rust()
            r['alerts'] += [{'key': c, 'mountpoint': None, 'data': {'proposal': 0}, 'resolved_at': f}
                            for c, f in ((cle, ferme), ('agent:proposal:9', None))]
            r['agent_proposals'] += [{'id': 8, 'status': etat, 'result': None}, {'id': 9, 'status': 'expired', 'result': None}]
            return self.releve(**r)
        base, fautes = banc.ecart_c_propositions_ia(self.rg, releve())
        self.assertEqual(fautes, [])
        lu = {x['key']: x.get('resolved_at') for x in map(json.loads, base['alerts'])}
        self.assertEqual((lu['agent:proposal:8'], lu['agent:proposal:9']), ('<horodatage>', None))
        for faux in (dict(etat='pending'), dict(etat='rejected'), dict(ferme='<horodatage>'), dict(cle='agent:proposal:80')):
            base, fautes = banc.ecart_c_propositions_ia(self.rg, releve(**faux))
            self.assertEqual(len(fautes), 1, faux)
            self.assertNotIn(True, [x.get('resolved_at') == '<horodatage>' and 'ferme' not in faux for x in map(json.loads, base['alerts'])])

    def test_reference_inattendue(self):
        def change(t, i, **k):
            r = self.rust()
            r[t][i] = dict(r[t][i], **k)
            return r
        for r in (dict(self.rust(), alerts=[]), change('alerts', 0, data={'mountpoint': None}), change('station_events', 0, type='state_changed'),
                  change('agent_proposals', 0, result={'event_seq': 2}), dict(self.rust(), moderation_log=[])):
            self.assertTrue(banc.ecart_c_propositions_ia(self.rg, self.releve(**r))[1])

    def test_scenario_nomme_seulement(self):
        rg = banc.ecarts_c_du_scenario(banc.regles(), 'aide')
        r = self.releve(**self.rust())
        self.assertEqual(banc.ecart_c_propositions_ia(rg, r), (r, []))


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

    def test_enregistrement_sur_meta_seulement(self):
        meta = {'methode': 'GET', 'chemin': '/api/v1/meta'}
        c = {'station_features': ['ssr_mode', 'recording'], 'x': 1}
        r = {'statut': 200, 'corps': json.loads(json.dumps(c)), 'texte': serde(c)}
        self.assertEqual(banc.ecart_c_elements(r, self.STATUS, self.rg), [])
        self.assertEqual(r['corps'], c)
        self.assertEqual(len(banc.ecart_c_elements(r, meta, self.rg)), 1)
        rust = {'station_features': ['ssr_mode'], 'x': 1}
        self.assertEqual((r['corps'], r['texte']), (rust, serde(rust)))
        r = {'statut': 200, 'corps': {'station_features': ['ssr_mode', 'recording', 'recording']}}
        self.assertEqual(len(banc.ecart_c_elements(r, meta, self.rg)), 1)
        self.assertEqual(r['corps']['station_features'], c['station_features'])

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


    def test_valeur_dans_une_liste(self):
        scen, req = {'nom': 'agents'}, {'nom': 'propositions après décisions'}
        corps = lambda seq, rang=4: {'proposals': [{'result': {'event_seq': seq} if i == rang else None} for i in range(6)]}  # noqa: E731
        a, b = ({'statut': 200, 'corps': corps(s), 'texte': serde(corps(s))} for s in (3, 1))
        b2, dits = banc.ecart_c_valeurs(a, b, req, scen, self.rg)
        self.assertEqual((b2, len(dits)), (a, 1))
        for a2, x in ((a, dict(b, corps=corps(2))), (dict(a, corps=corps(3, 5)), b), (a, dict(b, corps={'proposals': []}))):
            self.assertEqual(banc.ecart_c_valeurs(a2, x, req, scen, self.rg), (x, []))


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


class PositionDecipede(unittest.TestCase):
    """Contrat decipede_releve : position fixe du Rust, relevé du C, le reste comparé."""
    REQ = {'nom': 'config : base avec référence', 'chemin': '/api/v1/decipede/${dtok}/config.json?b=0123456789ABCDEF'}

    def test_releve(self):
        e = next(e for e in json.loads(banc.ECARTS_C.read_text())['requetes'] if e.get('contrat') == 'decipede_releve')
        self.assertEqual(e['scenarios'], ['decipede_firmware'])
        corps = {**e['champs_rust'], 'ntrip_mountpoint': 'DEC1', 'rtcm_interval': 1}
        a = {'statut': 200, 'corps': corps, 'texte': serde(corps)}
        attendu = {**e['champs_c'], 'ntrip_mountpoint': 'DEC1', 'rtcm_interval': 1}
        b, fautes = banc.ecart_c_contrat(e, self.REQ, a)
        self.assertEqual((b['corps'], b['texte'], fautes), (attendu, serde(attendu), []))
        for change in ({'base_duration': 60}, {'base_mode': 'fixed'}, {'base_lat': 44.9}, {'rtcm_interval': 2}):
            self.assertTrue(banc.ecarts(b, dict(b, corps={**attendu, **change})))
        # Une autre position chez le Rust, ou une base déjà en relevé : déclaration périmée.
        for change in ({'base_lat': 45.0}, {'base_mode': 'time'}, {'base_duration': 300}):
            c = {**corps, **change}
            self.assertTrue(banc.ecart_c_contrat(e, self.REQ, dict(a, corps=c, texte=serde(c)))[1])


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
        self.assertNotIn('suggested_mountpoints', d)
        self.assertEqual(d['auto_checks']['reasons'], [banc.MOTIF_OCCUPE, 'exclusion', 'zone', 'plafond par adresse atteint (2 en 24 h)'])
        self.assertEqual(len(avant['auto_checks']['reasons']), 3)
        r = banc.reference_liaison(json.loads(json.dumps(avant)))
        self.assertIs(r['attente_longue'], False)
        self.assertEqual(r['auto_checks'], d['auto_checks'])
        avant['auto_checks']['reasons'].pop(0)
        self.assertTrue(banc.ecart_c_contrat(e, req, a)[1])


class MigrationsDeclarees(unittest.TestCase):
    """Les migrations ajoutées après le gel de la référence figée du Rust sont toutes déclarées dans
    ecarts_c.json, sous leur numéro et leur nom (contrôle rapide, sans base ni hub)."""

    def test_chaque_migration_apres_le_gel_est_declaree(self):
        racine = Path(__file__).resolve().parents[3]
        fichiers = {}
        for f in sorted((racine / 'crates' / 'hub' / 'migrations').glob('*.sql')):
            numero, nom = f.stem.split('_', 1)
            fichiers[int(numero)] = (nom.replace('_', ' '), f)
        with gzip.open(Path(__file__).resolve().parents[1] / 'tests' / 'reference-rust' / 'banc'
                       / 'scenarios' / 'inspection.json.gz', 'rt', encoding='utf-8') as g:
            lignes = json.load(g)['releves']['bases:avant']['_sqlx_migrations']
        figees = {json.loads(l)['version'] for l in lignes}
        self.assertIn(1, figees)
        declarees = {}
        for e in json.loads(banc.ECARTS_C.read_text())['tables']['_sqlx_migrations']:
            m = re.match(r"version = (\d+) AND description = '([^']+)'", e['ou'])
            self.assertIsNotNone(m, e['ou'])
            declarees[int(m[1])] = m[2]
        attendues = {v: nom for v, (nom, _) in fichiers.items() if v not in figees}
        self.assertEqual(declarees, attendues)


class ValeurMasqueeHorsChaine(unittest.TestCase):
    """Une valeur du passage masquée hors chaîne (un port fermé) : la ligne se relit et ressort telle quelle."""

    def test_ligne_avec_port_masque(self):
        ligne = '{"mountpoint": "LOC1", "remote_host": "127.0.0.1", "remote_port": ${BANC_PORT_FERME}}'
        ref, rejoue = banc.bases_rejouees(banc.regles(), {'nom': 'inspection'})
        releve = {'bases': [ligne]}
        self.assertEqual(ref(releve)['bases'], [ligne])
        self.assertEqual(rejoue({}, releve)['bases'], [ligne])


if __name__ == '__main__':
    unittest.main(verbosity=1)
