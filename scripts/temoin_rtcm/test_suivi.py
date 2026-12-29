# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vecteurs fabriqués en mémoire, sans réseau ni base de données."""
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
import suivi as s

ORIGINE = 315964800 - 18


def paquet(t, station=23, suite=False, numero=1077):
    modele = numero % 10
    chaine = f"{numero:012b}{station:012b}{t:030b}{int(suite)}" + '0' * 18
    chaine += '1' + '0' * 63 + '1' + '0' * 31 + '1'
    chaine += '0' * ((18 if modele in (4, 6) else 36) + (48, 63, 65, 80)[modele - 4])
    taille = (len(chaine) + 7) // 8
    bloc = b'\xd3' + taille.to_bytes(2, 'big') + int(chaine.ljust(taille * 8, '0'), 2).to_bytes(taille, 'big')
    return bloc + s.crc24q(bloc).to_bytes(3, 'big')


class Suivi(unittest.TestCase):
    def setUp(self):
        self.t = s.Temoin(23, 1, reference=True)

    def envoyer(self, seconde, epoch=None, ref=False, **kwargs):
        epoque = seconde if epoch is None else epoch
        self.t.recevoir(paquet(round(1000 * epoque) % s.SEMAINE, **kwargs), seconde,
                        ORIGINE + seconde, ref)

    def test_flux_fige_avec_crc_valide(self):
        for i in range(10):
            self.envoyer(i, 0)
        r = self.t.cloturer(10)
        self.assertEqual((r['etat'], r['recues'], r['crc'], r['repetitions']), ('fige', 1, 0, 9))
        self.assertEqual(self.t.cloturer(15)['etat'], 'silence')

    def test_reprise_et_lacune_amont_sans_perte_de_transport(self):
        for t in (0, 1, 4, 5, 6):
            self.envoyer(t, ref=True)
            self.envoyer(t)
        r = self.t.cloturer(7)
        self.assertEqual((r['pertes'], r['comparees'], r['lacunes'], r['etat']), (0, 3, 2, 'pertes'))
        for i in range(7, 12):
            self.envoyer(i)
        self.assertEqual(self.t.cloturer(12)['etat'], 'ok')

    def test_reference_avant_apres_et_inversion(self):
        for i in (0, 1, 2, 3, 4):
            self.envoyer(i, ref=True)
        self.envoyer(0)
        self.envoyer(2)
        self.envoyer(2.2, 1)
        self.envoyer(4)
        a = self.t.cloturer(5)
        self.assertEqual((a['comparees'], a['pertes'], a['inversions']), (3, 0, 1))
        b = self.t.cloturer(10)
        self.assertEqual((b['comparees'], b['pertes']), (2, 1))
        self.assertIsNone(self.t.cloturer(15)['pertes'])

    def test_recepteur_melange(self):
        self.envoyer(1, station=24)
        r = self.t.cloturer(2)
        self.assertEqual((r['etat'], r['station'], r['recues']), ('invalide', 1, 0))

    def test_reference_repetee_en_limite_de_fenetre(self):
        self.envoyer(2, ref=True)
        a = self.t.cloturer(5)
        self.assertEqual((a['comparees'], a['pertes'], a['lacunes']), (1, 1, None))
        self.envoyer(5, 2, ref=True)
        b = self.t.cloturer(10)
        self.assertEqual((b['comparees'], b['pertes']), (0, None))

    def test_crc_decoupage_et_resynchronisation(self):
        mauvais = bytearray(paquet(0))
        mauvais[-1] ^= 1
        for octet in b'abc' + mauvais + paquet(0) + paquet(1000):
            self.t.recevoir(bytes([octet]), 1, ORIGINE + 1)
        r = self.t.cloturer(2)
        self.assertEqual((r['crc'], r['recues'], r['etat']), (1, 2, 'degrade'))

    def test_fin_de_groupe_et_fin_absente(self):
        self.envoyer(0, suite=True)
        self.envoyer(0, numero=1094)
        self.envoyer(1, suite=True)
        self.envoyer(2)
        r = self.t.cloturer(3)
        self.assertEqual((r['recues'], r['incompletes']), (2, 1))

    def test_temps_des_constellations(self):
        for mode in (4, 5, 6, 7):
            for base, t in ((107, 0), (108, 10782000), (109, 0), (110, 0), (111, 0), (112, s.SEMAINE-14000)):
                self.assertEqual(s.msm(paquet(t, numero=base * 10 + mode)[3:-3], 18), (23, 0, False))
        self.assertIsNone(s.msm(paquet(s.SEMAINE)[3:-3], 18))

    def test_semaine(self):
        for i in (-2, -1, 0, 1):
            self.envoyer(i)
        r = self.t.cloturer(2)
        self.assertEqual((r['recues'], r['lacunes'], r['etat']), (4, 0, 'ok'))

    def test_age_et_cadence_ambigue(self):
        self.envoyer(4, 0)
        self.assertEqual(self.t.cloturer(5)['etat'], 'retard')
        self.envoyer(5)
        self.envoyer(6.5)
        r = self.t.cloturer(7)
        self.assertEqual((r['lacunes'], r['etat']), (None, 'degrade'))

    def test_silence_et_absence_de_reference(self):
        self.assertEqual(self.t.cloturer(5)['etat'], 'silence')
        for hz in (1, 2, 5, 10, 20):
            self.t = s.Temoin(23, hz)
            for i in range(5 * hz):
                self.envoyer(i / hz)
            r = self.t.cloturer(5)
            self.assertEqual((r['etat'], r['recues'], r['pertes']), ('ok', 5 * hz, None))


if __name__ == '__main__':
    unittest.main()
