#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle de l'oracle des QR codes du banc (banc/qr_lecture.py et verifier_qr de banc.py).

Sans hub ni base de données. Vérifie les deux sens :
  - un QR code juste est relu, et la réponse de mfa::setup qui le porte ne fait PAS d'écart,
    même sans l'oracle Rust (BANC_ORACLE absent) ;
  - un QR code abîmé (un seul module inversé, n'importe lequel), une zone calme rognée, un QR
    code qui porte une autre adresse, un secret ou un compte qui ne sont pas ceux de la réponse
    font TOUJOURS un écart.

Les trois QR codes d'essai ont été produits par le hub C (build/mh-auth-cli-san, commande « qr »),
puis relus par un lecteur extérieur (zbarimg 0.23, après conversion en PNG par rsvg-convert) :
leur contenu est donc connu autrement que par le lecteur essayé ici. Une ligne de la grille est
écrite en hexadécimal (1 = module foncé, zone calme comprise).

    python3 -I banc/essai_qr.py        (aussi : make banc-controle, par banc/essai_cumul.py)
"""
import copy
import json
import os
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402
import qr_lecture  # noqa: E402

# ADRESSE : version 8, masque 3, unité 4 ; relu aussi par zbar 0.23 ; nom affiché d'essai « Hub essai »
ADRESSE = (b'otpauth://totp/Hub%20essai:admin%40hub.exemple.invalid?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Hub%20essai&algorithm=SHA1&digits=6&period=30', 4, 57, '''
000000000000000
000000000000000
000000000000000
000000000000000
01fdc0c82da97f0
010552554def410
0174eac68a3b5d0
01750c2d8eba5d0
01744d57c3885d0
0104fb0c5d94410
01fd555555557f0
0001b05c60b3000
016e2dd7f8604b0
00a1ceaf9db8f00
01bef72a05f1940
01500115074bb90
0127c8cfc6706a0
00893cecd19e090
00c75eb00eb1760
00bb87f79368720
01d61e41c385b50
01292a8c28438f0
00c4b031e2773b0
00eac773babfa80
004eeb4adee8490
013acdebfd0ae00
007f325fc543f80
0091c44479971d0
019516bd4675560
015132bc5aaf1b0
01df7ea7deb5fc0
01fa03dc1f8ce00
019603bec1e1f20
0091eea7bbc1010
009d62e4b056eb0
0172a7d13493aa0
016e2bb5dc22720
01b92a2f8cba780
00e59c917d70a00
006064d06157dd0
00ecb19c2adf9d0
0052b162a30db40
008f5b0f3425860
00e0528de988210
01c6ac07e3c1f60
0001914448e1150
01fdda8d76d5570
0105c29c5a9d100
017463aff6ebf20
017542f40611750
01758580cf48b80
01044cdea9d3c40
01fd36d2a6fe870
000000000000000
000000000000000
000000000000000
000000000000000
''')
# CHIFFRES : version 1, masque 3, unité 7 ; relu aussi par zbar 0.23
CHIFFRES = (b'0123456789012345678901234', 7, 29, '''
00000000
00000000
00000000
00000000
01fd57f0
0105f410
017455d0
017565d0
0174e5d0
0104b410
01fd57f0
0001f000
016e74b0
00a1bcc0
0066eb20
0058e1a0
00bc9f00
0001a110
01fd3c40
01050310
01745ff0
017505a0
0175d400
01042a70
01fd4160
00000000
00000000
00000000
00000000
''')
# MAJUSCULES : version 2, masque 0, unité 7 ; relu aussi par zbar 0.23
MAJUSCULES = (b'ESSAI RTK 2026 $%*+-./:', 7, 33, '''
000000000
000000000
000000000
000000000
01fc247f0
010578410
0174c25d0
0174c85d0
0175495d0
0104e6410
01fd557f0
000013000
015473120
0030e9b70
00ac04760
012b8c640
0125055c0
00caa54b0
012c8aa90
008a60bc0
012411f00
0001bb130
01fc37500
01045d150
017565f00
0174e76a0
01750a190
0104606f0
01fd53c10
000000000
000000000
000000000
000000000
''')


def grille(essai):
    _, _, n, lignes = essai
    return [[int(b) for b in format(int(l, 16), '0%db' % n)] for l in lignes.split()]


def svg(g, unite):
    """Le SVG de mfa::qr_svg pour une grille (zone calme comprise)."""
    c = len(g) * unite
    d = ''.join(f'M{x * unite} {y * unite}h{unite}v{unite}H{x * unite}V{y * unite}'
                for y, l in enumerate(g) for x, v in enumerate(l) if v)
    return ('<?xml version="1.0" standalone="yes"?><svg xmlns="http://www.w3.org/2000/svg" version="1.1"'
            f' width="{c}" height="{c}" viewBox="0 0 {c} {c}" shape-rendering="crispEdges">'
            f'<rect x="0" y="0" width="{c}" height="{c}" fill="#ffffff"/><path fill="#000000" d="{d}"/></svg>')


SECRET = 'JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP'
COMPTE = 'admin@hub.exemple.invalid'
EMETTEUR = 'Hub essai'  # nom affiché d'essai, fixe (HUB_TOTP_ISSUER du hub C)
REQ = {'verifier_qr': {'compte': COMPTE, 'emetteur': EMETTEUR}}


def reponse(**remplace):
    d = {'secret': SECRET, 'otpauth_uri': ADRESSE[0].decode(), 'qr_svg': svg(grille(ADRESSE), ADRESSE[1])}
    d.update(remplace)
    return {'statut': 200, 'corps': json.dumps(d).encode()}


def ecarts(r, req=REQ):
    return banc.verifier_qr(r, req, 'essai')[0]


class Lecture(unittest.TestCase):
    def test_les_trois_qr_codes_sont_relus(self):
        for essai, version in ((ADRESSE, 8), (CHIFFRES, 1), (MAJUSCULES, 2)):
            r = qr_lecture.lire_svg(svg(grille(essai), essai[1]))
            self.assertEqual(r['contenu'], essai[0])
            self.assertEqual((r['version'], r['niveau'], r['zone_calme'], r['unite']), (version, 'M', 4, essai[1]))

    def test_un_seul_module_inverse_ou_qu_il_soit_est_toujours_vu(self):
        for essai in (ADRESSE, CHIFFRES, MAJUSCULES):
            g = grille(essai)
            n = len(g)
            for y in range(4, n - 4):
                for x in range(4, n - 4):
                    g[y][x] ^= 1
                    with self.assertRaises(qr_lecture.Illisible, msg=f'module {x},{y}'):
                        qr_lecture.lire_modules(g)
                    g[y][x] ^= 1

    def test_un_module_dans_la_zone_calme_est_vu(self):
        g = grille(CHIFFRES)
        for x, y in ((0, 0), (3, 10), (10, 3), (len(g) - 1, len(g) - 1)):
            g2 = copy.deepcopy(g)
            g2[y][x] = 1
            with self.assertRaises(qr_lecture.Illisible):
                qr_lecture.lire_modules(g2)

    def test_une_zone_calme_rognee_est_vue(self):
        g = [l[1:-1] for l in grille(CHIFFRES)[1:-1]]
        with self.assertRaisesRegex(qr_lecture.Illisible, 'zone calme'):
            qr_lecture.lire_modules(g)

    def test_un_svg_d_une_autre_forme_est_refuse(self):
        bon = svg(grille(CHIFFRES), CHIFFRES[1])
        for mauvais in (bon.replace('#000000', '#000001'), bon.replace('h7v7', 'h7v6', 1), bon + ' ',
                        bon.replace('<path', '<path transform="scale(2)"'), '', '<svg/>'):
            with self.assertRaises(qr_lecture.Illisible):
                qr_lecture.lire_svg(mauvais)


class ReponseDeMfaSetup(unittest.TestCase):
    def setUp(self):
        self.oracle = os.environ.pop('BANC_ORACLE', None)

    def tearDown(self):
        if self.oracle is not None:
            os.environ['BANC_ORACLE'] = self.oracle

    def test_reponse_juste_aucun_ecart_meme_sans_l_oracle_rust(self):
        self.assertEqual(ecarts(reponse()), [])

    def test_la_forme_commune_aux_deux_hubs_ne_contient_pas_le_secret(self):
        forme = banc.verifier_qr(reponse(), REQ, 'essai')[1]
        self.assertNotIn(SECRET, json.dumps(forme))
        self.assertEqual(forme, {'adresse': ADRESSE[0].decode().replace(SECRET, '<secret>')})

    def test_qr_code_d_une_autre_adresse(self):
        autre = ADRESSE[0].decode().replace('period=30', 'period=60')
        e = ecarts(reponse(otpauth_uri=autre))
        self.assertTrue(any('ne contient pas' in x for x in e), e)

    def test_qr_code_abime(self):
        g = grille(ADRESSE)
        g[30][30] ^= 1
        e = ecarts(reponse(qr_svg=svg(g, ADRESSE[1])))
        self.assertTrue(any('illisible' in x for x in e), e)

    def test_qr_code_qui_n_est_pas_celui_de_l_adresse(self):
        e = ecarts(reponse(qr_svg=svg(grille(CHIFFRES), CHIFFRES[1])))
        self.assertTrue(any('ne contient pas' in x for x in e), e)

    def test_secret_rendu_different_de_celui_de_l_adresse(self):
        # un autre secret valide (20 octets) : celui de l'adresse, lu à l'envers
        e = ecarts(reponse(secret=SECRET[::-1]))
        self.assertTrue(any('sans le secret rendu' in x for x in e), e)

    def test_autre_compte(self):
        e = ecarts(reponse(), {'verifier_qr': {'compte': 'autre@hub.exemple.invalid', 'emetteur': EMETTEUR}})
        self.assertTrue(any('ne désigne pas le compte' in x for x in e), e)

    def test_autre_nom_affiche(self):
        # la même réponse, attendue sous un autre nom affiché : le nom et l'émetteur sont faux
        e = ecarts(reponse(), {'verifier_qr': {'compte': COMPTE, 'emetteur': 'Autre hub'}})
        self.assertTrue(any('ne désigne pas le compte' in x for x in e), e)
        self.assertTrue(any('sans le secret rendu ou sans les réglages TOTP' in x for x in e), e)

    def test_secret_trop_court(self):
        court = 'JBSWY3DPEHPK3PXP'
        e = ecarts(reponse(secret=court, otpauth_uri=ADRESSE[0].decode().replace(SECRET, court)))
        self.assertTrue(any('10 octets' in x for x in e), e)

    def test_reponse_illisible(self):
        self.assertEqual(ecarts({'statut': 200, 'corps': b'{'}), ['hub essai : réponse de mfa::setup illisible'])
        self.assertEqual(ecarts({'statut': 200, 'corps': b'{"secret":"A"}'}),
                         ['hub essai : réponse de mfa::setup illisible'])


if __name__ == '__main__':
    unittest.main()
