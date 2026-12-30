#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essais sans serveur, sans flux et sans palier."""
from pathlib import Path
import copy
import math
import sys
import tempfile
import tomllib
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import grand_reseau as g


def releve():
    route = dict(appels=10000, erreurs=9, p95_ms=1000, max_ms=1000)
    return dict(bases=1000, rovers=10000, zone='france', situation='calme',
                historique=8640000, qc=28500, retours_ms=[60000]*1000,
                pauses_ms=[10001]*99 + [10000]*9901,
                age_ms={m: [1000]*98 + [2000, 2500] for m in g.metiers()},
                pertes_octets=0, contenus_differents=0, trames=500000, fausses_alertes=0,
                redemarrages_imprevus=0, tours_suivi_ms=[50]*60, tours_surveillance_ms=[20]*5,
                ressources=[dict(seconde=i, cpu=70, memoire=70, generateur=84.99,
                                 ecritures=20) for i in range(300)],
                routes={r: route.copy() for r in g.ROUTES}, action_verifiee=True)


class GrandReseau(unittest.TestCase):
    def test_paliers(self):
        p = g.paliers()
        self.assertEqual([next(p) for _ in range(7)], [(n, 10000) for n in (1000,1500,3000,5000,10000)]
                         + [(1500,15000),(1500,20000)])
        self.assertEqual(len(list(g.situations(1500, 10000))), 12)

    def test_flotte(self):
        for zone in ('france', 'monde'):
            for n in (10000, 15000, 20000):
                t = tomllib.loads(g.flotte(n, zone))
                self.assertEqual(sum(r['nombre'] for r in t['groupe']), n)
                self.assertEqual({r['scenario'] for r in t['groupe']}, g.metiers())
                self.assertNotIn('paliers', t['flotte'])
                self.assertEqual(t['caster']['hote'], '127.0.0.1')
                self.assertTrue(t['garde']['actif'])

    def test_sources(self):
        for zone in ('france', 'monde'):
            s = list(g.sources(1500, zone))
            self.assertEqual(len({x['mp'] for x in s}), 1500)
            self.assertEqual(sum(x['station'] for x in s), 150)
            self.assertEqual({x['msm'] for x in s}, {4, 7})
            self.assertEqual({x['octets_s'] for x in s}, {500, 1000, 1500})
            self.assertGreater(len({x['origine'] for x in s}), 1)
            self.assertTrue(all(x['origine'].startswith('127.') for x in s))

    def test_seuils(self):
        r = releve()
        self.assertEqual(g.bilan(r)['code'], 0)
        for cle, valeur in dict(pertes_octets=1, contenus_differents=1, fausses_alertes=1, qc=28499,
                                redemarrages_imprevus=1, retours_ms=[60001]*1000,
                                pauses_ms=[10001]*100+[0]*9900).items():
            with self.subTest(cle=cle):
                self.assertEqual(g.bilan(r | {cle: valeur})['code'], 1)
        r['age_ms']['statique'][-2] = 2001
        self.assertEqual(g.bilan(r)['code'], 1)

    def test_ressources(self):
        for cle, valeur, code in [('cpu',70.1,1),('memoire',70.1,1),('generateur',85,3),
                                  ('cpu',math.nan,4),('ecritures',None,4),('seconde',0,4)]:
            r = releve()
            r['ressources'][18][cle] = valeur
            self.assertEqual(g.bilan(r)['code'], code, cle)

    def test_route(self):
        for cle, valeur in [('max_ms',1001), ('erreurs',10)]:
            r = releve()
            r['routes']['/health'][cle] = valeur
            self.assertEqual(g.bilan(r)['code'], 1)

    def test_absences(self):
        r = releve()
        for cle in r:
            x = copy.deepcopy(r)
            del x[cle]
            self.assertNotEqual(g.bilan(x)['code'], 0, cle)
        r['pauses_ms'].pop()
        self.assertEqual(g.bilan(r)['code'], 4)
        r['pertes_octets'] = 1
        self.assertEqual(g.bilan(r)['code'], 1)
        self.assertTrue(g.bilan(r)['manques'])

    def test_garde(self):
        self.assertFalse(g.garde(10, 4*g.GIO, 20*g.GIO))
        self.assertTrue(g.garde(10, 4*g.GIO-1, 21*g.GIO))
        self.assertTrue(g.garde(10, 5*g.GIO, 20*g.GIO-1))
        self.assertTrue(g.garde(9, 5*g.GIO, 21*g.GIO))

    def test_frontiere_palier(self):
        with tempfile.TemporaryDirectory() as d:
            visites = []
            def lire(cas):
                visites.append(cas)
                return releve() | cas if len(visites) <= 12 else releve()
            self.assertEqual(g.campagne(lire, Path(d)), 4)
            self.assertEqual(len(visites), 13)
            self.assertEqual(visites[-1]['bases'], 1500)
            self.assertIn('12/12', (Path(d)/'rapport.md').read_text(encoding='utf-8'))

    def test_arret(self):
        with tempfile.TemporaryDirectory() as d:
            visites = []
            def lire(cas):
                visites.append(cas)
                return releve() | {'pertes_octets': 1}
            self.assertEqual(g.campagne(lire, Path(d)), 1)
            self.assertEqual(len(visites), 1)


if __name__ == '__main__':
    unittest.main()
