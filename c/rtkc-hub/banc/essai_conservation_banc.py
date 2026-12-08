#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle de la règle de comparaison de l'écart voulu « conservation » (banc/conservation.py).

Sans hub ni base de données : des lignes écrites à la main, de part et d'autre de la borne de
182 jours, à la seconde près. Vérifie les deux sens :
  - une ligne que le C doit effacer est retirée du côté Rust (182 j + 1 s), une ligne que le C
    doit garder ne l'est pas (182 j − 1 s), ni une ligne d'une autre table ;
  - une faute du C (ligne gardée qu'il devait effacer, ou effacée à tort) fait TOUJOURS un écart,
    puisque seul le côté Rust est filtré.

    python3 -I banc/essai_conservation_banc.py        (aussi : make banc-controle)
"""
import datetime
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import conservation as c  # noqa: E402

MAINTENANT = datetime.datetime(2026, 12, 9, 12, 0, 0, tzinfo=datetime.timezone.utc)


def iso(delta_s, forme='pg'):
    d = MAINTENANT - datetime.timedelta(days=182) + datetime.timedelta(seconds=delta_s)
    if forme == 'pg':
        return d.strftime('%Y-%m-%dT%H:%M:%S.%f') + '+00:00'
    return d.strftime('%Y-%m-%dT%H:%M:%S.%f')[:-3] + 'Z'


VIEUX, JEUNE, RECENT = iso(-1), iso(1), MAINTENANT.isoformat()


class Bornes(unittest.TestCase):
    def cas(self, table, ligne, attendu):
        self.assertEqual(c.a_effacer(table, ligne, MAINTENANT), attendu, (table, ligne))

    def test_tables(self):
        cas = [
            ('login_seen', {'last_seen': '{}'}),
            ('user_sessions', {'last_seen': '{}', 'revoked_at': None}),
            ('user_sessions', {'last_seen': RECENT, 'revoked_at': '{}'}),
            ('ip_blocks', {'lifted_at': '{}', 'expires_at': None}),
            ('ip_blocks', {'lifted_at': None, 'expires_at': '{}'}),
            ('decipede_seen', {'last_seen_at': '{}'}),
            ('pairing_requests', {'state': 'refused', 'updated_at': '{}', 'expires_at': RECENT}),
            ('pairing_requests', {'state': 'pending', 'updated_at': RECENT, 'expires_at': '{}'}),
            ('moderation_log', {'at': '{}'}),
            ('alerts', {'resolved_at': None, 'opened_at': '{}'}),
        ]
        for table, modele in cas:
            for valeur, attendu in ((VIEUX, True), (JEUNE, False), (iso(-1, 'api'), True), (iso(1, 'api'), False)):
                ligne = {k: (valeur if v == '{}' else v) for k, v in modele.items()}
                self.cas(table, ligne, attendu)

    def test_jamais_effaces(self):
        trois_ans = (MAINTENANT - datetime.timedelta(days=1100)).isoformat()
        self.cas('ip_blocks', {'lifted_at': None, 'expires_at': None, 'created_at': trois_ans}, False)
        self.cas('ip_blocks', {'lifted_at': JEUNE, 'expires_at': VIEUX}, False)  # levé récemment
        self.cas('pairing_requests', {'state': 'pending', 'updated_at': VIEUX, 'expires_at': JEUNE}, False)
        self.cas('alerts', {'resolved_at': VIEUX, 'opened_at': VIEUX}, False)  # résolue : autre purge
        self.cas('sessions', {'ended_at': VIEUX}, False)  # table hors de la règle
        self.cas('login_seen', {'last_seen': None}, False)

    def test_formes_de_date(self):
        for v in ('2026-06-10 11:59:59.123456+00', '2026-06-10T11:59:59+00:00', '2026-06-10T11:59:59.1Z',
                  '2026-06-10T13:59:59.123456789+02:00'):
            self.assertEqual(c.date(v).replace(microsecond=0),
                             datetime.datetime(2026, 6, 10, 11, 59, 59, tzinfo=datetime.timezone.utc), v)
        with self.assertRaises(ValueError):
            c.date('2026-06-10T11:59:59')


class Comparaison(unittest.TestCase):
    """Le banc compare la sortie de la règle (côté Rust) aux lignes du C, sans filtre côté C."""

    RUST = [{'key': 'purge:ouverte', 'resolved_at': None, 'opened_at': VIEUX},
            {'key': 'purge:gardee', 'resolved_at': None, 'opened_at': JEUNE},
            {'key': 'purge:resolue', 'resolved_at': VIEUX, 'opened_at': VIEUX}]

    def test_c_conforme(self):
        c_ok = [self.RUST[1], self.RUST[2]]
        self.assertEqual(c.lignes('alerts', self.RUST, MAINTENANT), c_ok)

    def test_c_garde_a_tort(self):
        self.assertNotEqual(c.lignes('alerts', self.RUST, MAINTENANT), self.RUST)

    def test_c_efface_a_tort(self):
        self.assertNotEqual(c.lignes('alerts', self.RUST, MAINTENANT), [self.RUST[2]])

    def test_autre_table_intacte(self):
        self.assertEqual(c.lignes('sessions', self.RUST, MAINTENANT), self.RUST)

    def test_reponse(self):
        masque = lambda r: dict(r, opened_at='<opened_at>')  # noqa: E731
        brut = {'alerts': self.RUST, 'n': 3}
        cibles = [masque(x) for x in c.alertes(brut, MAINTENANT)]
        self.assertEqual(cibles, [masque(self.RUST[0])])
        norme = {'alerts': [masque(r) for r in self.RUST], 'n': 3}
        self.assertEqual(c.retirer(norme, cibles), ({'alerts': norme['alerts'][1:], 'n': 3}, []))
        # liste triée par le banc (ordre indifférent) : retirée par son contenu, pas par sa place
        trie = sorted(norme['alerts'], key=lambda x: x['key'])
        self.assertEqual(c.retirer(trie, cibles)[0], [x for x in trie if x['key'] != 'purge:ouverte'])
        # rien à retirer : réponse inchangée
        self.assertEqual(c.alertes(self.RUST[1:], MAINTENANT), [])
        # objets qui ne sont pas des alertes : jamais retenus
        self.assertEqual(c.alertes([{'key': 'x', 'opened_at': VIEUX}], MAINTENANT), [])
        # une cible absente du corps comparé reste signalée (le banc en fait un écart)
        self.assertEqual(c.retirer({'alerts': []}, cibles), ({'alerts': []}, cibles))

if __name__ == '__main__':
    r = unittest.main(exit=False, verbosity=1).result
    print(f'essai_conservation_banc : {r.testsRun} essais, {len(r.failures) + len(r.errors)} échec(s)')
    sys.exit(0 if r.wasSuccessful() else 1)
