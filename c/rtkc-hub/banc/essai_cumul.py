#!/usr/bin/env python3
"""Contrôle de la comparaison de la table `traffic` du banc (règle `lignes_cumulees`, banc.py).

Sans hub ni base de données : des lignes écrites à la main, telles que les deux hubs les rangent.
Vérifie les deux sens :
  - les mêmes octets répartis autrement sur les minutes du scénario ne font PAS d'écart ;
  - un compteur faussé d'un côté (octets, clients, base en trop, ligne ancienne, minute non
    entière) fait TOUJOURS un écart.

    python3 -I banc/essai_cumul.py        (aussi : make banc-controle)
"""
import copy
import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402

REGLE = banc.regles()['lignes_cumulees']['traffic']
DEBUT = 1796184780.0  # 02/12/2026 04:13:00 UTC, début d'une minute


def ligne(minute, base, rx, tx, clients):
    return {'minute': minute, 'mountpoint': base, 'rx_bytes': rx, 'tx_bytes': tx, 'clients_max': clients}


# Le tour du hub Rust tombe à 04:13:59,97 : tout va dans la minute 04:13.
RUST = [ligne('2026-12-02T04:13:00+00:00', 'LOC1', 3000, 11000, 3),
        ligne('2026-12-02T04:13:00+00:00', 'LOC2', 0, 0, 0),
        ligne('2026-12-01T04:13:00+00:00', 'ANCIEN', 2, 0, 0)]
# Le même tour du hub C tombe à 04:14:00,13 : les derniers octets vont dans la minute 04:14.
C = [ligne('2026-12-02T04:13:00+00:00', 'LOC1', 2000, 11000, 3),
     ligne('2026-12-02T04:14:00+00:00', 'LOC1', 1000, 0, 2),
     ligne('2026-12-02T04:13:00+00:00', 'LOC2', 0, 0, 0),
     ligne('2026-12-02T04:14:00+00:00', 'LOC2', 0, 0, 0),
     ligne('2026-12-01T04:13:00+00:00', 'ANCIEN', 2, 0, 0)]


def releve(lignes, cumul=True):
    """Comme `instantane` : cumul (ou non), horodatages masqués, lignes triées."""
    lignes = banc.cumuler(copy.deepcopy(lignes), REGLE, DEBUT) if cumul else copy.deepcopy(lignes)
    for r in lignes:
        r['minute'] = '<horodatage>'
    return {'traffic': sorted(json.dumps(r, sort_keys=True, ensure_ascii=False) for r in lignes)}


def ecarts(a, b, cumul=True):
    return banc.comparer_bases(releve(a, cumul), releve(b, cumul))


class Cumul(unittest.TestCase):
    def test_le_defaut_ligne_par_ligne_le_changement_de_minute_faisait_un_ecart(self):
        self.assertTrue(ecarts(RUST, C, cumul=False))

    def test_memes_octets_repartis_autrement_sur_les_minutes_aucun_ecart(self):
        self.assertEqual(ecarts(RUST, C), [])

    def test_tout_ce_qui_est_compte_reste_dans_le_releve(self):
        lignes = [json.loads(l) for l in releve(C)['traffic']]
        loc1 = next(r for r in lignes if r['mountpoint'] == 'LOC1')
        self.assertEqual((loc1['rx_bytes'], loc1['tx_bytes'], loc1['clients_max']), (3000, 11000, 3))
        self.assertEqual(loc1['lignes_cumulees'], 'minutes entières du scénario')
        self.assertEqual(sorted(r['mountpoint'] for r in lignes), ['ANCIEN', 'LOC1', 'LOC2'])

    def mutation(self, changer):
        faux = copy.deepcopy(C)
        changer(faux)
        self.assertTrue(ecarts(RUST, faux), 'un compteur faussé doit faire un écart')

    def test_mutation_un_octet_recu_en_trop(self):
        self.mutation(lambda c: c[1].update(rx_bytes=1001))

    def test_mutation_un_octet_envoye_en_moins(self):
        self.mutation(lambda c: c[0].update(tx_bytes=10999))

    def test_mutation_un_client_en_trop(self):
        self.mutation(lambda c: c[1].update(clients_max=4))

    def test_mutation_un_client_en_moins(self):
        self.mutation(lambda c: c[0].update(clients_max=2))

    def test_mutation_une_base_en_trop(self):
        self.mutation(lambda c: c.append(ligne('2026-12-02T04:14:00+00:00', 'LOC9', 0, 0, 0)))

    def test_mutation_une_base_oubliee(self):
        self.mutation(lambda c: [c.pop(3), c.pop(2)])

    def test_mutation_octets_ranges_sous_une_autre_base(self):
        self.mutation(lambda c: c[1].update(mountpoint='LOC2'))

    def test_mutation_ligne_ancienne_modifiee(self):
        self.mutation(lambda c: c[4].update(rx_bytes=3))

    def test_lignes_anciennes_comparees_une_a_une(self):
        # Deux lignes anciennes (posées par un scénario) ne se cumulent pas : même total, écart.
        a = [ligne('2026-12-01T04:13:00+00:00', 'ANCIEN', 2, 0, 0), ligne('2026-12-01T04:14:00+00:00', 'ANCIEN', 2, 0, 0)]
        b = [ligne('2026-12-01T04:13:00+00:00', 'ANCIEN', 1, 0, 0), ligne('2026-12-01T04:14:00+00:00', 'ANCIEN', 3, 0, 0)]
        self.assertTrue(ecarts(a, b))

    def test_mutation_minute_non_entiere(self):
        self.mutation(lambda c: c[1].update(minute='2026-12-02T04:14:07+00:00'))

    def test_colonne_inconnue_refusee(self):
        with self.assertRaises(RuntimeError):
            banc.cumuler([dict(RUST[0], nouvelle=1)], REGLE, DEBUT)

    def test_la_frontiere_est_le_debut_de_la_minute_du_scenario(self):
        # La minute où le scénario commence est cumulée ; celle d'avant ne l'est pas.
        self.assertEqual(len(banc.cumuler([ligne('2026-12-02T04:13:00+00:00', 'A', 1, 0, 0),
                                           ligne('2026-12-02T04:14:00+00:00', 'A', 1, 0, 0)], REGLE, DEBUT)), 1)
        self.assertEqual(len(banc.cumuler([ligne('2026-12-02T04:12:00+00:00', 'A', 1, 0, 0),
                                           ligne('2026-12-02T04:13:00+00:00', 'A', 1, 0, 0)], REGLE, DEBUT)), 2)


def load_tests(loader, tests, pattern):
    """« make banc-controle » lance ce fichier : il emmène aussi le contrôle de l'oracle des QR
    codes du banc (banc/essai_qr.py)."""
    import essai_qr
    tests.addTests(loader.loadTestsFromModule(essai_qr))
    return tests


if __name__ == '__main__':
    unittest.main(verbosity=1)
