# -*- coding: utf-8 -*-
"""Essais des scripts du banc, sans simulateur ni moteur.

    python3 -m unittest discover -s bench/vbs-alternative -p "test_*.py"
"""

import math
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import banc  # noqa: E402
import ddcomp  # noqa: E402
import nav_galileo  # noqa: E402
import realisme  # noqa: E402
import rover  # noqa: E402

MU = 3.986004418e14
OMEGA_E = 7.2921151467e-5


def position_galileo(bloc, t_semaine):
    """Position ECEF d'un satellite à partir d'un bloc RINEX (sans termes harmoniques)."""
    l1 = nav_galileo.nombres(bloc[1], 4)
    l2 = nav_galileo.nombres(bloc[2], 4)
    l3 = nav_galileo.nombres(bloc[3], 4)
    l4 = nav_galileo.nombres(bloc[4], 4)
    l5 = nav_galileo.nombres(bloc[5], 4)
    a = l2[3] ** 2
    n = math.sqrt(MU / a ** 3) + l1[2]
    tk = t_semaine - l3[0]
    m = l1[3] + n * tk
    e = l2[1]
    ecc = m
    for _ in range(20):
        ecc = m + e * math.sin(ecc)
    nu = math.atan2(math.sqrt(1 - e * e) * math.sin(ecc), math.cos(ecc) - e)
    u = nu + l4[2]
    r = a * (1 - e * math.cos(ecc))
    i = l4[0] + l5[0] * tk
    omega = l3[2] + (l4[3] - OMEGA_E) * tk - OMEGA_E * l3[0]
    xp, yp = r * math.cos(u), r * math.sin(u)
    return (xp * math.cos(omega) - yp * math.cos(i) * math.sin(omega),
            xp * math.sin(omega) + yp * math.cos(i) * math.cos(omega),
            yp * math.sin(i))


BLOC = [
    "E01 2026 10 31 11 00 00-8.051656186581D-05 7.247535904753D-13 0.000000000000D+00\n",
    "     1.100000000000D+01 0.000000000000D+00 0.000000000000D+00 6.723047913931D-02\n",
    "     0.000000000000D+00 3.589626401663D-03 0.000000000000D+00 5.440588203430D+03\n",
    "     5.580000000000D+05 0.000000000000D+00 8.246824701922D-03 0.000000000000D+00\n",
    "     9.856952657986D-01 0.000000000000D+00 3.768451122430D-01-7.999976088258D-09\n",
    "     1.000000000000D-10 5.160000000000D+02 2.442000000000D+03 0.000000000000D+00\n",
    "     0.000000000000D+00 0.000000000000D+00 0.000000000000D+00 0.000000000000D+00\n",
    "     5.580000000000D+05 4.000000000000D+00 0.000000000000D+00 0.000000000000D+00\n",
]


class NavGalileo(unittest.TestCase):
    def test_le_recul_ne_change_ni_l_orbite_ni_l_horloge(self):
        entete = ["     3.04           N: GNSS NAV DATA    M: Mixed            RINEX VERSION / TYPE\n",
                  "                                                            END OF HEADER\n"]
        sortie = nav_galileo.reculer(entete + BLOC, 4200.0)
        recule = sortie[2:]
        self.assertTrue(recule[0].startswith("E01 2026 10 31 09 50 00"))
        self.assertAlmostEqual(nav_galileo.nombres(recule[3], 4)[0], 558000.0 - 4200.0)
        for t in (554400.0, 556000.0, 558900.0):
            avant = position_galileo(BLOC, t)
            apres = position_galileo(recule, t)
            self.assertLess(max(abs(a - b) for a, b in zip(avant, apres)), 2e-4)
        af = nav_galileo.nombres(BLOC[0], 23)
        af2 = nav_galileo.nombres(recule[0], 23)
        # horloge à t = toe d'origine : af0 d'origine, à mieux qu'un centième de millimètre
        self.assertAlmostEqual(af2[0] + af2[1] * 4200.0, af[0], delta=3e-14)

    def test_les_autres_constellations_ne_sont_pas_touchees(self):
        gps = [l.replace("E01", "G01") for l in BLOC]
        entete = ["                                                            END OF HEADER\n"]
        self.assertEqual(nav_galileo.reculer(entete + gps, 4200.0), entete + gps)


class Rover(unittest.TestCase):
    def test_bilan(self):
        lignes = [(100.0, "float", 0.50, 0.3), (101.0, "fixed", 0.01, 0.02),
                  (102.0, "fixed", 0.06, 0.00), (103.0, "fixed", 0.01, -0.12),
                  (104.0, "fixed", 0.02, 0.01)]
        b = rover.bilan(lignes, debut=90.0, attendues=10)
        self.assertEqual(b["epoques"], 10)
        self.assertEqual(b["fixees"], 4)
        self.assertAlmostEqual(b["taux_fixation"], 0.4)
        self.assertEqual(b["fausses"], 2)          # 6 cm en plan ; 12 cm en hauteur
        self.assertEqual(b["fausses_nettes"], 0)   # aucune au double des seuils
        nette = rover.bilan(lignes + [(105.0, "fixed", 0.11, 0.0)], debut=90.0, attendues=10)
        self.assertEqual((nette["fausses"], nette["fausses_nettes"]), (3, 1))
        self.assertEqual(b["plus_longue_fausse"], 2)
        self.assertAlmostEqual(b["premiere_fixation_s"], 11.0)

    def test_aucune_fixation(self):
        b = rover.bilan([(1.0, "float", 0.4, 0.1)], debut=0.0, attendues=5)
        self.assertEqual(b["fixees"], 0)
        self.assertIsNone(b["premiere_fixation_s"])
        self.assertIsNone(b["plan_median_mm"])

    def test_geodesique_et_enu(self):
        lat, lon, h = rover.geodesique(4615567.7193, 314657.8398, 4376055.6243)
        self.assertAlmostEqual(math.degrees(lat), 43.6, places=4)
        self.assertAlmostEqual(math.degrees(lon), 3.9, places=4)
        self.assertAlmostEqual(h, 60.0, delta=0.5)
        # un mètre vers le haut reste un mètre vers le haut
        haut = (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))
        e, n, u = rover.enu(haut, lat, lon)
        self.assertAlmostEqual(u, 1.0, places=9)
        self.assertAlmostEqual(math.hypot(e, n), 0.0, places=9)

    def test_sortie_mrtklib(self):
        with tempfile.NamedTemporaryFile("w", suffix=".pos", delete=False) as f:
            f.write("% program : mrtk\n")
            f.write("2026/10/31 10:15:18.000   4615567.7193    314657.8398   4376055.6243   2  12\n")
            f.write("2026/10/31 10:15:19.000   4615567.7293    314657.8398   4376055.6243   1  12\n")
            chemin = f.name
        try:
            lignes = rover.lire_pos(chemin)
            self.assertEqual([x[1] for x in lignes], ["float", "fixed"])
            self.assertAlmostEqual(lignes[1][0] - lignes[0][0], 1.0)
            b = rover.noter_pos(chemin, (4615567.7193, 314657.8398, 4376055.6243),
                                lignes[0][0], 2)
            self.assertEqual((b["fixees"], b["fausses"]), (1, 0))
        finally:
            os.unlink(chemin)


class Comparaison(unittest.TestCase):
    def test_resume_et_centile(self):
        r = ddcomp.resume([0.010, -0.010, 0.030, -0.030])
        self.assertEqual(r["n"], 4)
        self.assertAlmostEqual(r["moyenne_mm"], 0.0)
        self.assertAlmostEqual(r["eq_mm"], 1000 * math.sqrt(0.0005))
        self.assertAlmostEqual(r["max_mm"], 30.0)
        self.assertIsNone(ddcomp.resume([]))
        self.assertEqual(ddcomp.centile([3, 1, 2], 0.5), 2)

    def test_lissage(self):
        # bruit alterné de 1 cm autour d'un biais de 2 cm : la moyenne d'une minute rend le biais
        serie = [(5 * k, 0.02 + (0.01 if k % 2 else -0.01)) for k in range(60)]
        lisse = ddcomp.lisser(serie, 60.0)
        self.assertGreater(len(lisse), 40)
        self.assertTrue(all(abs(x - 0.02) < 0.002 for x in lisse))
        # un trou de plus de 30 s : la fenêtre repart, rien n'est moyenné à travers
        troue = [(0, 1.0), (5, 1.0), (10, 1.0), (100, -1.0), (105, -1.0)]
        self.assertEqual(ddcomp.lisser(troue, 60.0), [])

    def test_signal_voisin_ignore_l_attribut(self):
        mesures = {"C1C": 2.0e7, "L1C": 1.0e8, "L2L": 8.0e7}
        self.assertEqual(ddcomp.signal_voisin(mesures, "L", "2"), 8.0e7)
        self.assertIsNone(ddcomp.signal_voisin(mesures, "L", "5"))

    def test_lecture_rinex(self):
        texte = (
            "     3.04           OBSERVATION DATA    M: Mixed            RINEX VERSION / TYPE\n"
            "G    4 C1C L1C C2L L2L                                      SYS / # / OBS TYPES\n"
            "                                                            END OF HEADER\n"
            "> 2026 10 31 10 00 18.0000000  0  1\n"
            "G02  22525815.935   118371527.688    22525809.777    92241036.104\n"
            "> 2026 10 31 10 00 19.0000000  0  1\n"
            "G02  22525915.935   118372527.6881   22525909.777    92242036.104\n")
        with tempfile.NamedTemporaryFile("w", suffix=".obs", delete=False) as f:
            f.write(texte)
            chemin = f.name
        try:
            epoques, types = ddcomp.lire_rinex(chemin)
            self.assertEqual(types["G"], ["C1C", "L1C", "C2L", "L2L"])
            cles = sorted(epoques)
            self.assertEqual(cles[1] - cles[0], 1)
            self.assertAlmostEqual(epoques[cles[0]]["G02"]["L2L"], 92241036.104)
            # l'indicateur de perte de verrouillage collé à la phase n'est pas lu comme un chiffre
            self.assertAlmostEqual(epoques[cles[1]]["G02"]["L1C"], 118372527.688)
        finally:
            os.unlink(chemin)


class Banc(unittest.TestCase):
    def test_disposition(self):
        for indice, (_, _, d) in enumerate(banc.CAS):
            bases = banc.disposition(d, indice)
            self.assertEqual([b[0] for b in bases], banc.BASES)
            distances = [math.hypot(b[1], b[2]) for b in bases]
            self.assertAlmostEqual(distances[0], d, places=6)
            # la maîtresse est bien la base la plus proche de la cible
            self.assertTrue(all(x > distances[0] for x in distances[1:]))
            # et la cible est entourée : les bases couvrent plus d'un demi-tour
            azimuts = sorted(math.degrees(math.atan2(b[1], b[2])) % 360 for b in bases)
            trous = [(b - a) % 360 for a, b in zip(azimuts, azimuts[1:] + azimuts[:1])]
            self.assertLess(max(trous), 180.0)

    def test_antenne_au_centre_sans_ionosphere(self):
        l1, l2 = (float(x) for x in banc.antenne(20.0).split(":"))
        self.assertAlmostEqual(l2 - l1, 20.0, places=1)
        f1, f2 = 1575.42e6, 1227.60e6
        sans_iono = (f1 * f1 * l1 - f2 * f2 * l2) / (f1 * f1 - f2 * f2)
        self.assertAlmostEqual(sans_iono, 0.0, delta=0.1)

    def test_toute_voie_a_un_titre_et_un_outil_connu(self):
        for nom, v in banc.VOIES.items():
            self.assertTrue(v["titre"], nom)
            if "outil" in v:
                self.assertIn(v["outil"], ("vbsd_amont", "vbsd_variante", "vbsd_alt"))

    def test_les_variantes_sont_des_arguments_de_realisme(self):
        for nom, arguments in banc.VARIANTES.items():
            for a in arguments[::2]:
                self.assertTrue(a.startswith("--"), nom)


class Realisme(unittest.TestCase):
    def test_tirages_reproductibles_et_independants_de_l_ordre(self):
        a = realisme.Tirages(7)
        b = realisme.Tirages(7)
        b.de("AUX1", "G05", "2")
        self.assertEqual(a.de("MAIT", "G02", "1"), b.de("MAIT", "G02", "1"))
        self.assertNotEqual(a.de("MAIT", "G02", "1"), a.de("MAIT", "G02", "2"))
        self.assertNotEqual(realisme.Tirages(8).de("MAIT", "G02", "1"), a.de("MAIT", "G02", "1"))

    def test_familles(self):
        self.assertEqual([e for _, e in realisme.GARDE["f9p"]["G"]], ["1C", "2L"])
        self.assertEqual(len(realisme.GARDE["tri"]["E"]), 3)
        # Parc mêlé : L2 P(Y) seul, ou L2 P(Y) et L2C.
        self.assertEqual([e for _, e in realisme.GARDE["um980"]["G"]], ["1C", "2W", "5Q"])
        self.assertIn("2L", [e for _, e in realisme.GARDE["mosaic"]["G"]])
        for f in realisme.GARDE:
            self.assertIn(f, realisme.RECEPTEUR)


class Tuiles(unittest.TestCase):
    def test_poids_des_decalages(self):
        import tuiles
        for rayon in (3.0, 10.0, 20.0):
            w = tuiles.poids_distance(rayon, [float(d) for d in banc.DECALAGES_KM], pas=0.1)
            self.assertAlmostEqual(sum(w), 1.0, places=9)
            # Rien au-delà du rayon (la tranche la plus proche d'un décalage plus grand reste vide).
            for d, x in zip(banc.DECALAGES_KM, w):
                if d > rayon + 1.6:
                    self.assertEqual(x, 0.0, (rayon, d))
        # Distance moyenne d'un point d'un hexagone de rayon R : environ 0,61 R.
        w = tuiles.poids_distance(10.0, [float(d) for d in range(0, 11)], pas=0.05)
        moyenne = sum(a * b for a, b in zip(w, range(0, 11)))
        self.assertAlmostEqual(moyenne, 6.1, delta=0.15)

    def test_tranches_de_meme_reference(self):
        etats = {10: "tuile", 11: "tuile", 12: "perso", 13: "perso", 15: "tuile"}
        self.assertEqual(banc.tranches_de(etats, 10, 16),
                         [[10, 12, "tuile"], [12, 14, "perso"], [14, 15, "repli"],
                          [15, 16, "tuile"]])

    def test_voies_f(self):
        for d in banc.DECALAGES_KM:
            self.assertIn("F%d" % d, banc.VOIES)
            self.assertIn("Fs%d" % d, banc.VOIES)
            self.assertIn("aucun", banc.VOIES["Fs%d" % d]["options"])


if __name__ == "__main__":
    unittest.main()
