#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Écart voulu des levés dans la comparaison du service PPP avec le Rust (compare_gnss_ppp_live.py, leve_voulu).

Sans hub ni base. Un levé réel du relevé figé est repris tel que le C l'écrit : seuls la durée utile, son
avertissement et les quatre champs propres au C sont admis, avec les valeurs attendues. Toute autre différence
reste un écart. Lancé par « make essai-comparaison-leves » (dans make check).
"""
import gzip
import json
import sys
import unittest
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_gnss_ppp_live as cl  # noqa: E402

GEL = ICI.parent / 'tests/reference-rust/oracle-effets/valgrind-ppp-live.json.gz'
PEU = 'trop peu de solutions, durée utile inconnue : 24 h recommandées'


def leve_du_gel():
    """Première ligne de levé calculé du relevé figé : [« v », numéro, colonnes]."""
    def lignes(v):
        if isinstance(v, list) and len(v) == 3 and v[0] == 'v' and '"itrf2020"' in str(v[2]):
            yield v
        elif isinstance(v, (list, dict)):
            for x in v.values() if isinstance(v, dict) else v:
                yield from lignes(x)
    return next(lignes(json.loads(gzip.decompress(GEL.read_bytes()))))


class Leves(unittest.TestCase):
    def setUp(self):
        self.rust = leve_du_gel()
        self.avant, brut, self.apres = cl.resultat_du_leve(self.rust[2])
        self.assertEqual(brut['solutions'], ('n', '1.0'))
        texte = self.rust[2][len(self.avant):len(self.rust[2]) - len(self.apres)]
        self.r = json.loads(texte)

    def ligne(self, obj, avant=None):
        return ['v', self.rust[1], (self.avant if avant is None else avant) + json.dumps(obj, ensure_ascii=False) + self.apres]

    def du_c(self, **champs):
        """Le même levé écrit par le C (une solution : durée inconnue), puis `champs` changés."""
        v = dict(self.r, step_s=None, hours=None, check_retained_enu=[0.1, 0.2, 0.3],
                 check_retained_minus_last_enu=[0.0, 0.0, 0.0], mesures_n={'part_4gal': 1.0})
        v['warnings'] = [PEU if a.startswith('session de ') else a for a in v['warnings']]
        v.update(champs)
        v.setdefault('warnings_text', [dict(code='essai', fr=a.replace('.', ','), en='test') for a in v['warnings']])
        return v

    def admis(self, rust, c):
        neuf, n = cl.ecart_des_leves([rust], [c])
        self.assertEqual(neuf, [rust] if n else [c])
        return bool(n)

    def test_leve_voulu(self):
        self.assertTrue(self.admis(self.rust, self.ligne(self.du_c())))

    def test_autre_difference_gardee(self):
        for champs in (dict(hours=0.0), dict(step_s=30.0), dict(warnings=self.r['warnings']), dict(warnings=[]),
                       dict(warnings=self.du_c()['warnings'] + ['autre']), dict(solutions=2.0), dict(fixed=1.0), dict(antenna={}),
                       dict(sigma_enu=[None] * 3), dict(check_ge_minus_g_enu=[0.0, 0.0, 0.0]), dict(autre=1),
                       dict(itrf2020=dict(self.r['itrf2020'], arp=[1.0, 2.0, 3.0])), dict(mesures_n={'part_4gal': 1.5}), dict(mesures_n=None),
                       dict(check_retained_enu=[0.1, 0.2]), dict(check_retained_enu=[None] * 3),
                       dict(check_retained_minus_last_enu=[0.0, 0.0, 0.01]), dict(warnings_text=[]),
                       dict(warnings_text=[dict(code='essai', fr='autre phrase', en='test')]),
                       dict(warnings_text=[dict(code='essai', fr=a, en='') for a in self.du_c()['warnings']])):
            self.assertFalse(self.admis(self.rust, self.ligne(self.du_c(**champs))), champs)
        for absent in ('step_s', 'warnings_text', 'hours', 'mesures_n', 'check_retained_enu', 'check_retained_minus_last_enu', 'etrf2000'):
            v = self.du_c()
            del v[absent]
            self.assertFalse(self.admis(self.rust, self.ligne(v)), absent)
        self.assertFalse(self.admis(self.rust, self.ligne(self.du_c(), self.avant.replace('done', 'failed'))))
        autre = self.ligne(self.du_c())
        self.assertFalse(self.admis(self.rust, ['v', '99', autre[2]]))
        self.assertFalse(self.admis(self.rust, ['e', autre[1], autre[2]]))

    def test_duree_connue(self):
        session = 'session de %.1f h : 24 h recommandées'
        rust = self.ligne(dict(self.r, solutions=240.0, hours=8.0, warnings=[session % 8.0]))
        bon = dict(solutions=240.0, step_s=30.0, hours=2.0, warnings=[session % 2.0])
        self.assertTrue(self.admis(rust, self.ligne(self.du_c(**bon))))
        for faux in (dict(hours=2.1), dict(step_s=60.0), dict(step_s=None, hours=None, warnings=[PEU]), dict(warnings=[session % 8.0]),
                     dict(step_s=1.0, hours=240 / 3600, warnings=[session % 0.1])):
            self.assertFalse(self.admis(rust, self.ligne(self.du_c(**dict(bon, **faux)))), faux)


if __name__ == '__main__':
    unittest.main()
