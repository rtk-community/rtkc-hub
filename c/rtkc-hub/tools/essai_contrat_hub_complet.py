#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contre-épreuves locales des contrats de la pile complète.

Après verif-hub-complet ou verif-hub-complet-rust, exécuter depuis c/rtkc-hub
python3 -I tools/essai_contrat_hub_complet.py [chemin/vers/releve-c.json].
Le relevé brut reste intact. Les réglages de décembre et janvier sont synthétiques.
"""
import hashlib
import json
import sys
import subprocess
import unittest
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace
from tempfile import TemporaryDirectory
from unittest.mock import Mock, patch

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import verif_hub_complet as pile  # noqa: E402
import verif_cadre as cadre  # noqa: E402

INSTANT = 1767398925  # 3 janvier 2026 à 00 h 08 min 45 s UTC
TEMOIN = '{"key": "temoin", "value": 37}'


def cumul(annee, mois, debut, fin):
    return {'key': f'pages_publiques.cumul.{annee}-{mois:02d}', 'updated_at': '<horodatage>',
            'value': {'annee': annee, 'mois': mois, 'debut': debut, 'fin': fin,
                      'sondes': 0, 'sondes_ok': 0, 'volume_octets': 0}}


def projection(releves):
    lignes = [TEMOIN, json.dumps(cumul(2025, 12, 1764810540, 1767225600)),
              json.dumps(cumul(2026, 1, 1767225600, 1767398580))]
    c = SimpleNamespace(releve=releves, bases={'hub': {'settings': lignes}})
    return pile.projection_c(c, INSTANT, INSTANT)


def temoin_migration():
    f = pile.ARCHIVE_HISTORIQUE
    if not f.exists():
        f = pile.REFERENCE / cadre.nom_fige(pile.SCENARIO)
    return f.read_bytes()


class CycleDeVie(unittest.TestCase):
    def test_reference_active(self):
        dossier = cadre.charger_reference(pile.REFERENCE)
        fichier = dossier / cadre.nom_fige(pile.SCENARIO)
        d = json.loads(fichier.read_bytes())
        self.assertEqual(d['essai'], pile.SCENARIO)
        self.assertEqual(cadre.CoteFige(d).defauts, [])

    def test_remplacement_de_la_reference(self):
        with TemporaryDirectory() as dossier:
            active = Path(dossier) / cadre.nom_fige(pile.SCENARIO)
            archive = Path(dossier) / 'historique.json'
            brut = temoin_migration()
            active.write_bytes(brut)
            pile.conserver_historique(active, archive)
            self.assertEqual(archive.read_bytes(), brut)
            active.write_bytes(b'{}')
            pile.conserver_historique(active, archive)
            self.assertEqual(archive.read_bytes(), brut)
            archive.write_bytes(b'{}')
            with self.assertRaises(ValueError):
                pile.conserver_historique(active, archive)
            with self.assertRaises(ValueError):
                pile.conserver_historique(active, Path(dossier) / 'absente.json')

    def test_demontage_en_echec_et_arret_des_deux_piles(self):
        for erreur in (OSError(), subprocess.TimeoutExpired('umount', 30), SimpleNamespace(returncode=1)):
            piles = [SimpleNamespace(defauts=[], disque_essai='factice', arreter_services=Mock(),
                                     e=SimpleNamespace(terminer=Mock())) for _ in range(2)]
            piles[0].defauts.append('écart initial')
            with patch.object(pile.subprocess, 'run', side_effect=[erreur, SimpleNamespace(returncode=0)]) as essai:
                pile.fermer_piles(piles)
            self.assertEqual(essai.call_count, 2)
            for p in piles:
                p.arreter_services.assert_called_once_with()
                p.e.terminer.assert_called_once_with()
            self.assertEqual(piles[0].defauts[0], 'écart initial')
            self.assertIn('démontage', piles[0].defauts[1])
            self.assertEqual(piles[1].defauts, [])


class Historique(unittest.TestCase):
    def setUp(self):
        brut = temoin_migration()
        self.assertEqual(hashlib.sha256(brut).hexdigest(), pile.HISTORIQUE)
        self.initial = cadre.CoteFige(json.loads(brut))
        self.attendu = pile.migrer_temoin(self.initial)

    def test_alertes_et_migrations_conservees(self):
        avant, apres = self.initial, self.attendu
        self.assertEqual(avant.extra, apres.extra)
        for k in (16, 17, 32, 33, 39):
            self.assertEqual(avant.releve[k], apres.releve[k])
        a, b = [{j['version']: j for j in map(json.loads, x.bases['hub']['_sqlx_migrations'])}
                for x in (avant, apres)]
        self.assertEqual(max(a), 157)
        self.assertEqual(len(b), len(a) + 6)
        for n in range(153, 158):
            self.assertEqual(b[n + 3], dict(a[n], version=n + 3))
        for n in (153, 154, 155, 162, 163, 164):
            self.assertIs(b[n]['success'], True)
        self.assertEqual(avant.releve[18][1]['corps']['last']['disk_used_pct'], 99)

    def test_migrations_dans_le_dossier_configure(self):
        import donnees_hub
        import os

        source = donnees_hub.migrations()
        with TemporaryDirectory() as dossier, patch.dict(os.environ, HUB_MIGRATIONS=dossier):
            # Seules les six entrées complémentaires doivent être lues dans ce dossier.
            for version in (153, 154, 155, 162, 163, 164):
                fichier, = source.glob(f'{version:04d}_*.sql')
                copie = Path(dossier) / fichier.name
                copie.write_bytes(fichier.read_bytes())
            self.assertEqual(pile.migrer_temoin(self.initial).bases, self.attendu.bases)
            copie.write_bytes(copie.read_bytes() + b'\n')
            modifie = pile.migrer_temoin(self.initial)
            self.assertNotEqual(modifie.bases, self.attendu.bases)
            copie.unlink()
            with self.assertRaises(ValueError):
                pile.migrer_temoin(self.initial)

    def test_alertes_mcp_avec_deux_limites(self):
        cinq = deepcopy(self.initial.releve[39][1])
        six = deepcopy(cinq[5])
        six['result']['content'][0]['text'].append({'key': 'sixieme'})
        donnees = cinq + [six]
        attendu = pile.alertes_mcp_historiques(donnees)
        self.assertEqual(len(attendu), 7)
        self.assertEqual(attendu[5], six)
        self.assertEqual(len(cinq[5]['result']['content'][0]['text']), 5)
        for modification in (lambda r: r.pop(),
                             lambda r: r[7]['result']['content'][0]['text'].pop(),
                             lambda r: r[5]['result']['content'][0]['text'].reverse(),
                             lambda r: r[7]['result']['content'][0]['text'][0].update(level='info'),
                             lambda r: r[5].update(jsonrpc='1.0')):
            altere = deepcopy(donnees)
            modification(altere)
            with self.assertRaises(ValueError):
                pile.alertes_mcp_historiques(altere)

    def test_regressions_detectees(self):
        import banc
        import verif_integration as vi

        def verifier(changement):
            copie = deepcopy(self.attendu)
            changement(copie)
            self.assertTrue(vi.comparer(self.attendu, copie, banc))

        self.assertEqual(vi.comparer(self.attendu, deepcopy(self.attendu), banc), [])
        verifier(lambda x: x.bases['hub']['_sqlx_migrations'].pop())
        verifier(lambda x: x.bases['hub']['ssr_config'].clear())
        verifier(lambda x: x.releve[18][1]['corps']['db']['tables'].pop())
        verifier(lambda x: x.releve[18][1]['corps']['last'].update(disk_used_pct=98))
        verifier(lambda x: x.releve[17][1]['corps'].pop())
        verifier(lambda x: x.releve[39][1].pop())


class Contrats(unittest.TestCase):
    def setUp(self):
        self.releves = deepcopy(RELEVES)
        self.api = {nom.split('/api/v1/', 1)[1]: e['corps'] for nom, e in self.releves
                    if nom.startswith('flux en cours : GET /api/v1/')}
        self.mcp = dict(self.releves)['serveur MCP : réponses']
        self.alerte = next(x for x in self.api['alerts'] if x['key'] == pile.SAUVEGARDE)

    def test_comparaison_sans_modification_du_releve(self):
        self.api['bases']['autre_champ'] = 'inchangé'
        original = deepcopy(self.releves)
        c = projection(self.releves)
        self.assertEqual(self.releves, original)
        self.assertEqual(c.bases['hub']['settings'], [TEMOIN])
        api = dict(c.releve)['flux en cours : GET /api/v1/bases']['corps']
        self.assertEqual(api['autre_champ'], 'inchangé')
        self.assertNotIn('score_etat', api['items'][0])

    def test_champs_api_et_mcp(self):
        score = self.api['bases']['items'][0]
        outil = self.mcp[3]['result']['content'][0]['text']
        bref = self.mcp[1]['result']['content'][0]['text']['alerts_open']
        alerte = next(x for x in bref if x['key'] == pile.SAUVEGARDE)
        for obj, champ, faux in [
            (score, 'score_etat', 'ancien'), (score, 'score_etat', True),
            (outil, 'score_etat', None), (outil, 'health_score', True),
            (self.api['streams/B1/health'], 'features', ['agents', 'fleet_context']),
            (self.api['streams/B1/health'], 'features', ['agents', 'fleet_context', 'osnma', 'osnma']),
            (self.api['overview']['alerts_open'], 'warning', 17),
            (self.api['overview']['alerts_open'], 'warning', True),
            (self.alerte, 'message', 'modifié'), (self.alerte, 'level', 'critical'),
            (alerte, 'acked', 0), (alerte, 'source', 'autre'),
        ]:
            with self.subTest(champ=champ, faux=faux):
                ancien = obj[champ]
                obj[champ] = faux
                try:
                    with self.assertRaises(ValueError):
                        projection(self.releves)
                finally:
                    obj[champ] = ancien

    def test_alerte_unique(self):
        self.api['alerts'].append(self.alerte)
        with self.assertRaises(ValueError):
            projection(self.releves)
        self.api['alerts'].remove(self.alerte)
        self.api['alerts'].remove(self.alerte)
        with self.assertRaises(ValueError):
            projection(self.releves)

    def test_projection_sql(self):
        ligne = '\x1f'.join([pile.SAUVEGARDE, 'warning', 'serveur', '-', self.alerte['message'], '-', 'f'])
        self.assertEqual(pile.sans_sauvegarde_sql([ligne, 'autre']), ['autre'])
        for lignes in ([], [ligne, ligne], [ligne[:-1] + 't'], [ligne.replace('warning', 'critical')],
                       [ligne.replace(self.alerte['message'], 'modifié')]):
            with self.assertRaises(ValueError):
                pile.sans_sauvegarde_sql(lignes)

    def test_cumuls_mensuels(self):
        janvier = json.dumps(cumul(2026, 1, 1767225600, 1767398580))
        for champ, faux in [('mois', 11), ('volume_octets', False), ('sondes', 0.0), ('sondes_ok', 1),
                            ('debut', 1764810600), ('fin', 1767225599), ('autre', 0)]:
            with self.subTest(champ=champ):
                dec = cumul(2025, 12, 1764810540, 1767225600)
                dec['value'][champ] = faux
                with self.assertRaises(ValueError):
                    pile.sans_cumuls([json.dumps(dec), janvier], INSTANT, INSTANT)
        for lignes in ([janvier], [janvier, janvier], []):
            with self.assertRaises(ValueError):
                pile.sans_cumuls(lignes, INSTANT, INSTANT)


class PileSeule(unittest.TestCase):
    def test_pile_seule(self):
        """Une réponse en erreur, une source refusée, un outil MCP en échec, une trame non comptée : chacun est dit."""
        def mcp(i):
            return {'id': '<id>', 'result': {'isError': i == 13}}
        bon = [['GET /a', {'statut': 200, 'corps': {}}],
               ['réponse du caster aux sources', {'B1': 'ICY 200 OK', 'B2': 'ICY 200 OK'}],
               ['réponse du caster aux rovers', {'B1': 'ICY 200 OK', 'B1T': 'ICY 200 OK'}],
               ['serveur MCP : code de sortie et erreur standard', [0, '']],
               ['serveur MCP : réponses', [mcp(i) for i in (0, 10, 11, 12, 13, 14, 15)]]]
        comptes = {'B1': [10, 2, 0], 'B2': [20, 3, 0]}
        self.assertEqual(pile.defauts_c_seul(bon, comptes, comptes), [])
        for rang, valeur in ((0, {'statut': 500, 'corps': None}), (0, {'statut': 0, 'corps': None}),
                             (1, {'B1': 'ICY 200 OK', 'B2': 'ERROR - Bad Password'}), (1, {'B1': 'ICY 200 OK'}), (2, {}),
                             (3, [1, '']), (3, [0, 'erreur']), (4, []), (4, [mcp(i) for i in (0, 10, 11, 12, 13, 14, 13)]),
                             (4, [mcp(0), {'id': '<id>', 'error': {}}] + [mcp(i) for i in (11, 12, 13, 14, 15)])):
            with self.subTest(rang=rang, valeur=valeur):
                self.assertEqual(len(pile.defauts_c_seul([[n, valeur if k == rang else v] for k, (n, v) in enumerate(bon)], comptes, comptes)), 1)
        self.assertEqual(len(pile.defauts_c_seul(bon, {'B1': [10, 1, 0], 'B2': [20, 3, 0]}, comptes)), 1)


if __name__ == '__main__':
    chemin = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else ICI.parent / 'build/verif-hub-complet/releve-c.json'
    RELEVES = json.loads(chemin.read_text(encoding='utf-8'))
    unittest.main()
