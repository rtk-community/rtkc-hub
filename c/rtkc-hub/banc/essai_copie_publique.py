#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle des règles de la copie publique (banc/copie_publique.py, banc/copie_publique.json).

Sans hub ni base de données. Vérifie :
  - le codage des courriels refait ici (quoted-printable, en-têtes RFC 2047) redonne octet pour
    octet chaque courriel de la référence figée sous l'ancien nom, et un courriel recodé a les
    en-têtes et les longueurs de lignes du hub C (exemple écrit à la main) ; un courriel dont le
    recodage ne redonne pas la référence reste tel quel (l'écart reste) ;
  - SHA-512 crypt refait ici est celui d'openssl ; le sel de source.auth vient du préfixe de chaque
    côté ; une ligne de la référence n'est refaite que si son sel ET son mot de passe sont vérifiés ;
  - le manuel : seul le contenu de <nav> et de <main> est mis de côté, le reste de la page compte ;
  - les rapports d'erreur à nombre égal sont remis dans l'ordre de leur texte, jamais déplacés
    entre deux nombres différents ;
  - les en-têtes RINEX de la référence sont remis en colonnes seulement si la ligne d'avant la
    publication avait ses 60 colonnes ; les tailles des fichiers VBS ne changent que du nombre de
    noms lus dans le contenu relevé.

    python3 -I banc/essai_copie_publique.py        (aussi : make banc-controle)
"""
import base64
import gzip
import json
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import copie_publique as cp  # noqa: E402

REF = ICI.parent / 'tests' / 'reference-rust' / 'banc' / 'scenarios'
REGLES = cp.charger()
ANCIEN = cp.b64(REGLES['courriels']['ancien_b64'])
NOUVEAU = REGLES['courriels']['nouveau']


def courriels_reference():
    for f in sorted(REF.glob('*.json.gz')):
        nom = f.name[:-len('.json.gz')]
        scen = json.loads((ICI / 'scenarios' / f'{nom}.json').read_text(encoding='utf-8'))
        masques = [x[1] for x in scen.get('courriel_masques', [])]
        for m in json.loads(gzip.decompress(f.read_bytes()))['releves'].get('courriels') or ():
            yield nom, m, masques


class Courriels(unittest.TestCase):
    def test_reference_entiere_recodee(self):
        n = 0
        for nom, m, masques in courriels_reference():
            neuf, raison = cp.courriel_reference(m, REGLES['courriels'], masques)
            self.assertIsNone(raison, (nom, raison))
            self.assertIsNot(neuf, m, nom)
            n += 1
        self.assertGreaterEqual(n, 31)

    def test_recodage_comme_le_hub_c(self):
        # En-têtes du hub C (src/mail.c) pour le même courriel, sous le nouveau nom.
        self.assertEqual(cp.entete_adresse('From', NOUVEAU, 'hub@exemple.invalid'),
                         ['From: "Hub de RTK Community" <hub@exemple.invalid>'])
        self.assertEqual(cp.entete_texte('Subject', NOUVEAU + ' : mot de passe oublié'),
                         ['Subject: Hub de RTK Community : mot de passe =?utf-8?b?b3VibGnDqQ==?='])
        # et l'ancien nom redonne la référence (mots codés, pliage à 76)
        self.assertEqual(cp.entete_adresse('From', ANCIEN, 'hub@exemple.invalid'),
                         ['From: =?utf-8?b?' + REGLES['courriels']['ancien_b64'] + '?= <hub@exemple.invalid>'])
        self.assertEqual(len(cp.entete_texte('Subject', ANCIEN + ' : mot de passe oublié')), 2)

    def test_quoted_printable(self):
        self.assertEqual(cp.qp_encode(b'a=b \r\n'), b'a=3Db=20\r\n')
        self.assertEqual(cp.qp_encode('é'.encode()), b'=C3=A9')
        ligne = cp.qp_encode(b'x' * 100)
        self.assertEqual([len(x) for x in ligne.split(b'\r\n')], [76, 25])

    def test_reference_falsifiee_laissee(self):
        for nom, m, masques in courriels_reference():
            faux = dict(m, lignes=list(m['lignes']))
            faux['lignes'][0] += 1
            neuf, raison = cp.courriel_reference(faux, REGLES['courriels'], masques)
            self.assertIsNone(neuf, nom)
            self.assertTrue(raison)
            faux = dict(m, entetes=[x.replace('?= <', '?=  <') if x.startswith('From:') else x
                                    for x in m['entetes']])
            if faux['entetes'] != m['entetes']:
                self.assertIsNone(cp.courriel_reference(faux, REGLES['courriels'], masques)[0], nom)
            break

    def test_liste_entiere_dite(self):
        ref = [m for _, m, _ in courriels_reference()][:2]
        neuf, dits = cp.courriels(ref, REGLES, ())
        self.assertEqual(len(neuf), 2)
        self.assertEqual(len(dits), 2)
        self.assertEqual(cp.courriels(ref, {}, ()), (ref, []))


class SourceAuth(unittest.TestCase):
    def test_crypt_comme_openssl(self):
        self.assertTrue(shutil.which('openssl'), 'openssl absent (le banc en a besoin aussi)')
        for mdp, sel in (('mdp1', 'ONz.FE9Y.5.WMLft'), ('x' * 100, 'ab'), ('é', 'zz9/zz9/zz9/zz9/')):
            o = subprocess.run(['openssl', 'passwd', '-6', '-salt', sel, '-stdin'], input=mdp.encode(),
                               capture_output=True, check=True).stdout.decode().strip()
            self.assertEqual(cp.crypt_sha512(mdp, sel), o)

    def test_ligne_refaite_si_sel_et_mot_de_passe_verifies(self):
        r = REGLES['source_auth']
        ancien, nouveau = cp.b64(r['prefixe_reference_b64']), r['prefixe_c']
        s_old, s_new = cp.sel(ancien, 'BASE1', 'BASE1'), cp.sel(nouveau, 'BASE1', 'BASE1')
        ref = '# x\n' + 'BASE1:BASE1:' + cp.crypt_sha512('mdp1', s_old) + \
              f"\nadmin:admin:$6${cp.sel(ancien, 'admin', 'admin')}$<secret:banc_mapi>"
        c = '# x\n' + 'BASE1:BASE1:' + cp.crypt_sha512('mdp1', s_new) + \
            f"\nadmin:admin:$6${cp.sel(nouveau, 'admin', 'admin')}$<secret:banc_mapi>"
        neuf, n, laissees = cp.source_auth_reference(ref, ancien, nouveau, ['autre', 'mdp1'])
        self.assertEqual((neuf, n, laissees), (c, 2, []))
        # mot de passe introuvable : ligne laissée, l'écart reste
        neuf, n, laissees = cp.source_auth_reference(ref, ancien, nouveau, ['autre'])
        self.assertNotEqual(neuf, c)
        self.assertEqual(laissees, ['BASE1:BASE1'])
        # sel qui ne vient pas de l'ancien préfixe : ligne laissée
        faux = ref.replace(s_old, 'A' * 16)
        self.assertEqual(cp.source_auth_reference(faux, ancien, nouveau, ['mdp1'])[1], 1)
        # mot de passe nettoyé comme castercfg::clean
        ref2 = 'B:B:' + cp.crypt_sha512('a b c', cp.sel(ancien, 'B', 'B'))
        self.assertEqual(cp.source_auth_reference(ref2, ancien, nouveau, ['a;b:c'])[1], 1)


class Manuel(unittest.TestCase):
    PAGE = '<html><head>H</head><body><header>T</header><nav>S</nav><main>M</main><script>J</script></body></html>'

    def test_seuls_nav_et_main(self):
        m = cp.manuel(self.PAGE)
        self.assertNotIn('>S<', m)
        self.assertNotIn('>M<', m)
        self.assertEqual(m.replace(cp.MANUEL_CACHE, ''), self.PAGE.replace('>S<', '><').replace('>M<', '><'))
        self.assertNotEqual(cp.manuel(self.PAGE.replace('<header>T', '<header>U')), m)
        self.assertNotEqual(cp.manuel(self.PAGE.replace('J', 'K')), m)

    def test_page_inattendue(self):
        self.assertIsNone(cp.manuel(self.PAGE.replace('<main>M</main>', '')))
        self.assertIsNone(cp.manuel(self.PAGE + '<main>x</main>'))
        self.assertIsNone(cp.manuel(None))


class Egalites(unittest.TestCase):
    def test_ordre_a_egalite_seulement(self):
        t = 'x {"r":[{"n":2,"m":"b"},{"n":1,"m":"z"},{"n":1,"m":"a"}]} y'
        neuf, n = cp.ordonner_egalites(t, 'r', 'n')
        self.assertEqual(neuf, 'x {"r":[{"n":2,"m":"b"},{"n":1,"m":"a"},{"n":1,"m":"z"}]} y')
        self.assertEqual(n, 1)
        # rangés autrement que par nombre décroissant : laissés (l'écart reste)
        t2 = '{"r":[{"n":1,"m":"b"},{"n":2,"m":"a"}]}'
        self.assertEqual(cp.ordonner_egalites(t2, 'r', 'n'), (t2, 0))
        # texte d'une autre forme (blancs) : laissé
        t3 = '{"r": [{"n": 1, "m": "b"}, {"n": 1, "m": "a"}]}'
        self.assertEqual(cp.ordonner_egalites(t3, 'r', 'n'), (t3, 0))


class Rinex(unittest.TestCase):
    def regle(self):
        return REGLES['rinex']

    def test_colonnes_refaites(self):
        r = self.regle()
        ancien = [(cp.b64(x['ancien_b64']), x['nouveau']) for x in r['renommages']]
        prog_a, run_a = ancien[1][0] + ' 0.1.0', ancien[0][0]
        avant = f'{prog_a:<20}{run_a:<20}{"<date de création>":<20}PGM / RUN BY / DATE'
        publie = avant.replace(ancien[0][0], ancien[0][1]).replace(ancien[1][0], ancien[1][1])
        attendu = f'{"rtkc-hub 0.1.0":<20}{NOUVEAU:<20}{"<date de création>":<20}PGM / RUN BY / DATE'
        self.assertEqual(cp.ligne_rinex(publie, r), attendu)
        corps = '     3.04           OBSERVATION DATA    M: Mixed            RINEX VERSION / TYPE\n' + publie + '\n'
        neuf, n, laissees = cp.corps_rinex(corps, r)
        self.assertEqual((n, laissees), (1, 0))
        self.assertIn(attendu, neuf)

    def test_ligne_d_une_autre_largeur_laissee(self):
        r = self.regle()
        faux = 'rtkc-hub 0.1.0 ' + NOUVEAU + '  x   PGM / RUN BY / DATE'
        self.assertIsNone(cp.ligne_rinex(faux, r))
        corps = 'RINEX VERSION / TYPE\n' + faux
        self.assertEqual(cp.corps_rinex(corps, r)[1:], (0, 1))
        # corps qui n'est pas un fichier RINEX : rien
        self.assertEqual(cp.corps_rinex('texte ' + faux, r), ('texte ' + faux, 0, 0))

    def test_octets_fichiers(self):
        nom = REGLES['octets_fichiers']['renommages'][0]
        delta = len(cp.b64(nom['ancien_b64']).encode()) - len(nom['nouveau'].encode())
        rep = {'statut': 200, 'corps': {'files': {'base_cache': {'bytes': 100}, 'coordinates': {'bytes': 50}}},
               'texte': '{}'}
        fichiers = {'vbs/base_cache.json': '{"generator": "rtkc-hub"}', 'vbs/coordinates.json': '{}'}
        neuf, dits = cp.octets_fichiers(rep, fichiers, REGLES, 'GET', '/api/v1/vbs')
        self.assertEqual(neuf['corps']['files'], {'base_cache': {'bytes': 100 - delta}, 'coordinates': {'bytes': 50}})
        self.assertNotIn('texte', neuf)
        self.assertEqual(len(dits), 1)
        self.assertEqual(rep['corps']['files']['base_cache']['bytes'], 100)
        # autre route, ou contenu non relevé : rien
        self.assertEqual(cp.octets_fichiers(rep, fichiers, REGLES, 'GET', '/api/v1/vbs/decide')[1], [])
        self.assertEqual(cp.octets_fichiers(rep, None, REGLES, 'GET', '/api/v1/vbs')[1], [])


class Declarations(unittest.TestCase):
    def test_raisons_et_ancien_nom_code(self):
        for k, v in REGLES.items():
            if k.startswith('_'):
                continue
            self.assertTrue(v.get('raison'), k)
        texte = (ICI / 'copie_publique.json').read_text(encoding='utf-8')
        for a in (ANCIEN, cp.b64(REGLES['source_auth']['prefixe_reference_b64'])):
            self.assertNotIn(a, texte)
        self.assertEqual(base64.b64decode(REGLES['courriels']['ancien_b64']).decode(), ANCIEN)

    def test_manuel_requetes_existent(self):
        for s, noms in REGLES['manuel']['scenarios'].items():
            scen = json.loads((ICI / 'scenarios' / f'{s}.json').read_text(encoding='utf-8'))
            tous = [r.get('nom') for r in scen['requetes']]
            for n in noms:
                self.assertEqual(tous.count(n), 1, (s, n))


if __name__ == '__main__':
    unittest.main(verbosity=1)
