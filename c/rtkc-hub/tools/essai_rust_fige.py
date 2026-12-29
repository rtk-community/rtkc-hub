#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle de tools/rust_fige.py (côté Rust figé des cibles valgrind, sortie du Rust, étape 6),
sans Rust ni programme C : un faux « Rust » en Python, enregistré puis rejoué.

  - rejeu du même cas : la valeur gardée revient, sans relancer le calcul (forme comparée :
    octets longs remplacés par leur somme) ;
  - cas changé depuis le gel (clé absente) : AbsentDuGel ; cas du gel jamais rejoué : défaut ;
  - gel abîmé (somme du LISEZ-MOI fausse) : le rejeu s'arrête ;
  - même clé deux fois : arrêt (cas en double) ;
  - clé d'un lancement sans le dossier du passage (deux dossiers, même clé ; contenu d'un fichier
    d'entrée changé : autre clé) ;
  - ProgFige : réponse et effets relevés, dossier du passage remis à sa place au rejeu ;
  - ce que les pilotes ramènent au relevé (nom du logiciel) ou déclarent (bascule SSR sans relève) : ces
    champs-là, au texte exact, et rien d'autre.

    python3 -I tools/essai_rust_fige.py        (aussi : make rust-fige-check, dans make check)
"""
import gzip
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_gnss_sim  # noqa: E402
import compare_ssr  # noqa: E402
import reference_rust  # noqa: E402
import rust_fige  # noqa: E402


class FauxProg:
    def __init__(self, racine):
        self.racine, self.n = racine, 0

    def ask(self, ligne):
        self.n += 1
        (Path(self.racine) / 'ecrit.txt').write_text(ligne)
        return f'ok {self.racine}/ecrit.txt'

    def close(self):
        return 0


class Gel(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.jeu = Path(self.t.name) / 'jeu'
        self.avant = dict(os.environ)

    def tearDown(self):
        os.environ.clear()
        os.environ.update(self.avant)
        self.t.cleanup()

    def gel(self, enregistrer):
        if enregistrer:
            os.environ['RUST_FIGE_ENREGISTRER'] = '1'
        else:
            os.environ.pop('RUST_FIGE_ENREGISTRER', None)
        return rust_fige.Gel('essai', self.jeu)

    def figer(self, valeurs):
        g = self.gel(True)
        for k, v in valeurs.items():
            self.assertEqual(g.rust(k, lambda v=v: v), rust_fige.forme(v))
        self.assertEqual(g.fin(), [])
        reference_rust.lisez_moi(self.jeu, 'essai', '0' * 40)

    def test_rejeu(self):
        long = bytes(range(256)) * 20
        self.figer({'a': [0, b'court', long, (1, 2)], 'b': 'texte'})
        g = self.gel(False)
        appels = []
        self.assertEqual(g.rust('a', lambda: appels.append(1)), [0, b'court', rust_fige.forme(long), [1, 2]])
        self.assertEqual(g.rust('b', lambda: appels.append(1)), 'texte')
        self.assertEqual(appels, [])
        self.assertEqual(g.fin(), [])
        self.assertEqual(rust_fige.taille(rust_fige.forme(long)), len(long))

    def test_absent_et_jamais_rejoue(self):
        self.figer({'a': 1, 'b': 2})
        g = self.gel(False)
        with self.assertRaises(rust_fige.AbsentDuGel):
            g.rust('c', lambda: 3)
        g.rust('a', lambda: 1)
        self.assertEqual(len(g.fin()), 1)

    def test_gel_abime(self):
        self.figer({'a': 1})
        f = self.jeu / 'essai.json.gz'
        f.write_bytes(gzip.compress(gzip.decompress(f.read_bytes()).replace(b'1', b'2'), mtime=0))
        with self.assertRaises(SystemExit):
            self.gel(False)

    def test_cas_en_double(self):
        g = self.gel(True)
        g.rust('a', lambda: 1)
        with self.assertRaises(SystemExit):
            g.rust('a', lambda: 1)

    def test_cle_sans_racine(self):
        d1, d2 = Path(self.t.name) / 'r1', Path(self.t.name) / 'r2'
        for d in (d1, d2):
            d.mkdir()
            (d / 'in.obs').write_text('mêmes octets')
        c1 = rust_fige.cle_cas(1, ['post', str(d1 / 'in.obs')], {'SURVEY_DIR': f'{d1}/x'}, d1)
        c2 = rust_fige.cle_cas(1, ['post', str(d2 / 'in.obs')], {'SURVEY_DIR': f'{d2}/x'}, d2)
        self.assertEqual(c1, c2)
        (d2 / 'in.obs').write_text('autres octets')
        self.assertNotEqual(c1, rust_fige.cle_cas(1, ['post', str(d2 / 'in.obs')], {'SURVEY_DIR': f'{d2}/x'}, d2))
        self.assertNotEqual(c1, rust_fige.cle_cas(2, ['post', str(d1 / 'in.obs')], {'SURVEY_DIR': f'{d1}/x'}, d1))

    def test_prog_fige(self):
        r1, r2 = Path(self.t.name) / 'p1', Path(self.t.name) / 'p2'
        r1.mkdir()
        r2.mkdir()
        g = self.gel(True)
        p = rust_fige.ProgFige(g, FauxProg(r1), r1)
        ligne = 'cmd ' + f'{{"dir": "{r1}"}}'.encode().hex()
        r, e = p.ask(ligne, effets=lambda: (r1 / 'ecrit.txt').read_bytes(), contexte=['page', b'x'])
        self.assertEqual(r, f'ok {r1}/ecrit.txt')
        g.fin()
        reference_rust.lisez_moi(self.jeu, 'essai', '0' * 40)
        g = self.gel(False)
        p = rust_fige.ProgFige(g, None, r2)
        r, e2 = p.ask('cmd ' + f'{{"dir": "{r2}"}}'.encode().hex(), effets=lambda: None, contexte=['page', b'x'])
        self.assertEqual(r, f'ok {r2}/ecrit.txt')
        self.assertEqual(e2, e)
        self.assertEqual(g.fin(), [])
        g = self.gel(False)
        p = rust_fige.ProgFige(g, None, r2)
        with self.assertRaises(rust_fige.AbsentDuGel):
            p.ask('cmd ' + f'{{"dir": "{r2}"}}'.encode().hex(), effets=lambda: None, contexte=['autre page'])


class Ramenes(unittest.TestCase):
    def test_noms_du_releve(self):
        compare_gnss_sim.essai()

    def test_bascule_solitaire(self):
        compare_ssr.essai()


if __name__ == '__main__':
    unittest.main(verbosity=2)
