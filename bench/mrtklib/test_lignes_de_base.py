#!/usr/bin/env python3
"""Essais du banc « lignes de base réelles ». Pas de vrai moteur, pas de réseau : les fichiers sont
fabriqués ici, les adresses sont locales (file://) et les deux moteurs sont remplacés par de
petits programmes qui écrivent des positions connues."""
import datetime as dt
import gzip
import json
import math
import os
import stat
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

import lignes_de_base as ldb

# Trois stations fictives : A, B à ≈ 9 km à l'est de A, C à ≈ 60 km au nord de A.
A = ldb.llh_vers_ecef(43.60, 1.40, 200.0)
B = ldb.llh_vers_ecef(43.60, 1.5115, 150.0)
C = ldb.llh_vers_ecef(44.14, 1.40, 600.0)


def sinex(stations, epoque="26:299:43200"):
    lignes = ["%=SNX 2.02 EUR 26:320:00000 EUR 26:298:00000 26:305:00000 P 00009 2 S", "+SOLUTION/ESTIMATE",
              "*INDEX TYPE__ CODE PT SOLN _REF_EPOCH__ UNIT S __ESTIMATED VALUE____ _STD_DEV___"]
    n = 0
    for code, xyz in stations:
        for axe, v in zip(("STAX", "STAY", "STAZ"), xyz):
            n += 1
            lignes.append(" %5d %-6s %-4s  A    1 %s m    2 %21.14E 5.0E-04" % (n, axe, code, epoque, v))
    lignes += ["-SOLUTION/ESTIMATE", "%ENDSNX"]
    return "\n".join(lignes) + "\n"


def rinex(repere, antenne, hauteur, debut, n, pas=30, version="3.04"):
    """RINEX d'observations réduit à ce que le banc lit : en-tête et lignes d'époque."""

    def ligne(contenu, etiquette):
        return "%-60s%s" % (contenu, etiquette)

    t = [ligne("%9s           OBSERVATION DATA    M" % version, "RINEX VERSION / TYPE"),
         ligne(repere, "MARKER NAME"),
         ligne("%-20s%-20s%-20s" % ("12345", "SEPT POLARX5", "5.5.0"), "REC # / TYPE / VERS"),
         ligne("%-20s%-20s" % ("777", antenne), "ANT # / TYPE"),
         ligne("%14.4f%14.4f%14.4f" % (4627851.0, 119640.0, 4372993.0), "APPROX POSITION XYZ"),
         ligne("%14.4f%14.4f%14.4f" % (hauteur, 0.0, 0.0), "ANTENNA: DELTA H/E/N"),
         ligne("G    4 C1C L1C C2W L2W", "SYS / # / OBS TYPES"),
         ligne("E    4 C1C L1C C5Q L5Q", "SYS / # / OBS TYPES"),
         ligne("%10.3f" % pas, "INTERVAL"),
         ligne("", "END OF HEADER")]
    for k in range(n):
        e = debut + dt.timedelta(seconds=k * pas)
        t.append("> %04d %02d %02d %02d %02d %010.7f  0  0" % (e.year, e.month, e.day, e.hour, e.minute, e.second))
    return "\n".join(t) + "\n"


ANTEX = "\n".join([
    "%-60s%s" % ("     1.4            M", "ANTEX VERSION / SYST"),
    "%-60s%s" % ("", "START OF ANTENNA"),
    "%-60s%s" % ("%-20s%-20s" % ("LEIAR25.R4      LEIT", ""), "TYPE / SERIAL NO"),
    "%-60s%s" % ("", "END OF ANTENNA"),
    "%-60s%s" % ("%-20s%-20s" % ("TRM59800.00     NONE", ""), "TYPE / SERIAL NO"),
    "%-60s%s" % ("%-20s%-20s" % ("TRM59800.00     NONE", "5512354567"), "TYPE / SERIAL NO"),
    "%-60s%s" % ("%-20s%-20s" % ("BLOCK IIF           ", "G01"), "TYPE / SERIAL NO"),
]) + "\n"

# Les lignes de conf/benchmark/rtk.toml de MRTKLIB que le banc réécrit.
RTK_TOML = textwrap.dedent("""\
    [positioning]
    mode = "kinematic"                                 # (2:kinematic)
    signals = ["G1C", "G2W", "G5X", "E1C", "E5Q", "E7Q"]
    solution_type = "forward"
    dynamics = true                                    # kinematic
    systems = ["GPS", "Galileo", "QZSS", "BeiDou"]

    [positioning.snr_mask]
    rover_enabled = true
    base_enabled = false

    [positioning.atmosphere]
    ionosphere = "off"
    troposphere = "off"

    [ambiguity_resolution]
    mode = "fix-and-hold"

    [files]
    receiver_atx = "./tests/data/madocalib/igs20.atx"
    satellite_atx = ""
    """)

# Faux gnss-ppp : répond comme le vrai à la sonde de verifier_moteur, puis écrit une position par
# époque de 30 s dans la fenêtre : rover publié + 2 mm à l'est, flottant puis fixé à partir de la
# 4e époque ; en GPS seul, la 6e époque est fixée à 20 cm (fausse fixation).
FAUX_GNSS = textwrap.dedent("""\
    #!{python}
    import json, os, sys
    a = sys.argv[1:]
    o = dict(zip(a[1::2], a[2::2]))
    if "--nav" not in o:
        sys.exit("--nav requis avec des fichiers RINEX (éphémérides radiodiffusées)")
    x, y, z = (float(v) for v in os.environ["FAUX_ROVER"].split(","))
    with open(o["--csv"], "w") as f:
        f.write("utc,unix_s,lat_deg,lon_deg,h_ell_m,x_m,y_m,z_m,status,sigma_e_m,sigma_n_m,sigma_u_m,n_sat,ratio\\n")
        t, k = float(o["--start"]), 0
        while t <= float(o["--end"]):
            dz = 0.20 if (o["--systems"] == "G" and k == 5) else 0.0
            f.write("u,%.3f,0,0,0,%.4f,%.4f,%.4f,%s,0,0,0,9,5\\n" % (
                t + 315964800 - 18, x, y + 0.002, z + dz, "fixed" if k >= 3 else "float"))
            t += 30
            k += 1
    json.dump({"setup": {"signals": "G1C G2W", "q": float(o["--q"])}}, open(o["--json"], "w"))
    """)

# Faux mrtk : sans argument, sa version ; « post » écrit une position par minute (une époque sur
# deux manque), fixée dès la 2e, à 1 cm au nord du rover publié.
FAUX_MRTK = textwrap.dedent("""\
    #!{python}
    import datetime as dt, os, sys
    a = sys.argv[1:]
    if not a:
        print("mrtk: MRTKLIB unified CLI (MRTKLIB ver.9.9.9 git abcdef0)")
        sys.exit(0)
    i = a.index("-ts"); debut = dt.datetime.strptime(a[i + 1] + " " + a[i + 2], "%Y/%m/%d %H:%M:%S")
    i = a.index("-te"); fin = dt.datetime.strptime(a[i + 1] + " " + a[i + 2], "%Y/%m/%d %H:%M:%S")
    x, y, z = (float(v) for v in os.environ["FAUX_ROVER"].split(","))
    with open(a[a.index("-o") + 1], "w") as f:
        f.write("% program   : rnx2rtkp\\n")
        t, k = debut, 0
        while t <= fin:
            f.write("%s   %.4f   %.4f   %.4f   %d   9\\n" % (
                t.strftime("%Y/%m/%d %H:%M:%S.000"), x, y, z + 0.01, 1 if k >= 1 else 2))
            t += dt.timedelta(seconds=60)
            k += 1
    """)


class Temps(unittest.TestCase):
    def test_champs_d_adresse(self):
        c = ldb.champs_url("2026-299", "tlse00fra")
        # Lundi 26/10/2026 : semaine GPS 2442, qui commence le dimanche 25 (jour 298).
        self.assertEqual((c["aaaa"], c["jjj"], c["aa"]), ("2026", "299", "26"))
        self.assertEqual((c["semaine"], c["jour_semaine"], c["aaaa_sem"], c["jjj_sem"]), ("2442", "1", "2026", "298"))
        self.assertEqual((c["station"], c["sta4"], c["STA4"]), ("TLSE00FRA", "tlse", "TLSE"))
        c = ldb.champs_url("2026-003", semaines_arriere=1)
        # Samedi 3/01/2026 ; une semaine plus tôt, la semaine commence le dimanche 21/12/2025.
        self.assertEqual((c["aaaa_sem"], c["jjj_sem"]), ("2025", "355"))
        with self.assertRaises(ValueError):
            ldb.jour_date("26/10/2026")

    def test_adresses_dans_l_ordre_puis_semaines_precedentes(self):
        u = ldb.adresses(["https://a/{semaine}/E_{aaaa_sem}{jjj_sem}.SNX.gz", "https://b/{semaine}.snx"],
                         "2026-299", semaines_arriere=1)
        self.assertEqual(u, ["https://a/2442/E_2026298.SNX.gz", "https://b/2442.snx",
                             "https://a/2441/E_2026291.SNX.gz", "https://b/2441.snx"])
        self.assertEqual(ldb.adresses(["https://x/{aaaa}/{jjj}/{station}_R.crx.gz"], "2026-299", "tlmf00fra"),
                         ["https://x/2026/299/TLMF00FRA_R.crx.gz"])

    def test_sessions_sans_recouvrement(self):
        s = ldb.sessions("2026-299", 2)
        self.assertEqual(len(s), 12)
        self.assertEqual(s[0], (dt.datetime(2026, 10, 26), dt.datetime(2026, 10, 26, 1, 59, 59)))
        self.assertEqual(s[-1][1], dt.datetime(2026, 10, 26, 23, 59, 59))
        self.assertEqual(len(ldb.sessions("2026-299", 24)), 1)
        self.assertEqual(len(ldb.sessions("2026-299", 5)), 4)  # le reste du jour (4 h) est laissé
        self.assertEqual(len(ldb.sessions("2026-299", 1, maximum=3)), 3)
        self.assertEqual(ldb.secondes_gps(dt.datetime(2026, 10, 26)), 2442 * 604800 + 86400)


class Catalogue(unittest.TestCase):
    def test_catalogue_fourni(self):
        chemin = Path(__file__).with_name("jeux") / "lignes-de-base.json"
        cat = ldb.lire_catalogue(chemin)
        noms = [p["nom"] for p in cat["paires"] + cat["remplacantes"]]
        self.assertEqual(len(noms), len(set(noms)))
        # Les quatre distances de l'étape 1, plus la paire de contrôle à 1 km.
        self.assertEqual({p["classe_km"] for p in cat["paires"]}, {1, 10, 30, 60, 100})
        for p in cat["paires"] + cat["remplacantes"]:
            self.assertEqual((len(p["base"]), len(p["rover"])), (9, 9), p)
            self.assertLess(abs(p["km_approx"] - p["classe_km"]), 0.4 * p["classe_km"] + 0.5, p)
        for jour in cat["jours"]:
            ldb.jour_date(jour)
            for modeles in [cat["sources"][g] for g in ("obs", "nav", "atx")] + cat["sources"]["snx"]:
                for u in ldb.adresses(modeles, jour, "TLSE00FRA", semaines_arriere=2):
                    self.assertRegex(u, r"^(https|ftp)://[^{}]+$")
        # Une remplaçante ne vient que si on la nomme.
        self.assertEqual([p["nom"] for p in ldb.lire_catalogue(chemin, ["AXPV-CHRN"])["paires"]], ["AXPV-CHRN"])
        self.assertEqual(ldb.stations_du_catalogue(cat)[:3], ["TLSE00FRA", "TLSG00FRA", "TLMF00FRA"])


class Coordonnees(unittest.TestCase):
    def test_sinex_et_distances(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "ref.snx"
            # AAAA figure deux fois (deux solutions) : la dernière est gardée et le fait est noté.
            f.write_text(sinex([("AAAA", (1.0, 2.0, 3.0)), ("BBBB", B), ("CCCC", C)]).replace(
                "-SOLUTION/ESTIMATE",
                "     7 STAX   AAAA  A    2 26:299:43200 m    2 %21.14E 5.0E-04\n"
                "     8 STAY   AAAA  A    2 26:299:43200 m    2 %21.14E 5.0E-04\n"
                "     9 STAZ   AAAA  A    2 26:299:43200 m    2 %21.14E 5.0E-04\n"
                "    10 STAX   DDDD  A    1 26:299:43200 m    2 1.0E+06 5.0E-04\n"
                "-SOLUTION/ESTIMATE" % A), encoding="utf-8")
            s = ldb.lire_sinex(f)
        self.assertEqual(sorted(s), ["AAAA", "BBBB", "CCCC"])  # DDDD : incomplète, écartée
        self.assertEqual(s["AAAA"]["solutions"], 2)
        self.assertEqual(s["AAAA"]["epoque"], "26:299:43200")
        for v, w in zip(s["AAAA"]["xyz"], A):
            self.assertAlmostEqual(v, w, places=4)
        self.assertAlmostEqual(ldb.distance_km(A, B), 9.0, delta=0.1)
        self.assertAlmostEqual(ldb.distance_km(A, C), 60.0, delta=0.2)

    def test_excentricite_et_hauteur_d_antenne(self):
        # SET1 (RGP, 11/11/2026) : la référence publie l'antenne (excentricité nulle), l'en-tête
        # RINEX la met 0,5 m au-dessus du repère. Sans décalage au catalogue : signalée, bloquée.
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "ref.snx"
            f.write_text(sinex([("AAAA", A), ("BBBB", B)]).replace(
                "+SOLUTION/ESTIMATE",
                "+SITE/ECCENTRICITY\n"
                "*CODE PT SOLN T _DATA START_ __DATA_END__ AXE __UP__ __NORTH_ __EAST__\n"
                " AAAA  A    1 P 26:299:00000 26:299:86370 UNE   0.0000   0.0000   0.0000\n"
                "-SITE/ECCENTRICITY\n+SOLUTION/ESTIMATE"), encoding="utf-8")
            s = ldb.lire_sinex(f)
        self.assertEqual(s["AAAA"]["excentricite_haut_m"], 0.0)
        self.assertNotIn("excentricite_haut_m", s["BBBB"])
        pub = s["AAAA"]
        self.assertEqual(ldb.accorder_hauteur(pub, 0.005), (pub, None, None))  # sous 1 cm : rien
        self.assertEqual(ldb.accorder_hauteur(s["BBBB"], 0.5), (s["BBBB"], None, None))  # pas vérifiable
        _, bloquant, _ = ldb.accorder_hauteur(pub, 0.5)
        self.assertIn("0.5000 m dans le RINEX, 0.0000 m dans la référence (écart -0.5000 m)", bloquant)
        repere = {"decalage_m": -0.5, "source": "en-tête RINEX"}
        corrigee, bloquant, note = ldb.accorder_hauteur(pub, 0.5, repere)
        self.assertIsNone(bloquant)
        self.assertIn("-0.5000 m sur la verticale ; en-tête RINEX", note)
        self.assertEqual(corrigee["xyz_publiee"], pub["xyz"])
        self.assertAlmostEqual(ldb.ecef_to_llh(*corrigee["xyz"])[2] - ldb.ecef_to_llh(*pub["xyz"])[2], -0.5, places=6)
        self.assertAlmostEqual(ldb.distance_km(corrigee["xyz"], pub["xyz"]), 0.0005, places=9)
        _, bloquant, _ = ldb.accorder_hauteur(pub, 0.5, {"decalage_m": -0.3, "source": "?"})
        self.assertIn("le catalogue décale de -0.3000 m, la référence et le RINEX de -0.5000 m", bloquant)

    def test_coordonnees_donnees_a_la_main(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "c.csv"
            f.write_text("station,x,y,z\n# commentaire\nMICH00FRA,%.4f,%.4f,%.4f\n" % C, encoding="utf-8")
            c = ldb.lire_coordonnees_csv(f)
            self.assertEqual(list(c), ["MICH"])
            self.assertAlmostEqual(c["MICH"]["xyz"][2], C[2], places=3)
            f.write_text("MICH,1,2\n", encoding="utf-8")
            with self.assertRaises(ValueError):
                ldb.lire_coordonnees_csv(f)

    def test_carte_de_densite(self):
        stations = {"A": A, "B": B, "C": C}
        proches = ldb.paires_proches(stations, [10, 60, 100])
        self.assertEqual([(a, b) for a, b, _, _ in proches[10]], [("A", "B")])
        self.assertEqual({(a, b) for a, b, _, _ in proches[60]}, {("A", "C"), ("B", "C")})
        self.assertEqual(proches[100], [])
        voisines, resume = ldb.densite(stations)
        self.assertEqual(voisines[0][:2], ("A", "B"))
        self.assertEqual(resume["stations"], 3)
        self.assertAlmostEqual(resume["min_km"], 9.0, delta=0.1)
        self.assertAlmostEqual(resume["max_km"], 60.0, delta=1.0)
        self.assertEqual(ldb.densite({"A": A}), ([], None))
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "bases.csv"
            f.write_text("nom,lat,lon,h,famille\nA,43.60,1.40,200,um980\nB,43.60,1.5115,150,um980\n"
                         "C,44.14,1.40,f9p\nD,%.3f,%.3f,%.3f,f9p\n" % C, encoding="utf-8")
            xyz, familles = ldb.charger_stations([str(f)])
            self.assertEqual(familles, {"A": "um980", "B": "um980", "C": "f9p", "D": "f9p"})
            self.assertAlmostEqual(ldb.distance_km(xyz["A"], xyz["B"]), 9.0, delta=0.1)
            self.assertLess(ldb.distance_km(xyz["D"], C), 0.001)  # donnée en ECEF
            md = ldb.distances_md(xyz, familles, centre=(43.6, 1.45), rayon_km=30, cibles=[10, 60])
        self.assertIn("| toutes | 2 | 9.0 | 9.0 |", md)  # C et D sont hors du rayon de 30 km
        self.assertIn("| um980 | 2 |", md)
        self.assertIn("| A – B | 9.0 | -50 | 0 |", md)
        self.assertIn("## Paires proches de 60 km\n\nAucune", md)


class Fichiers(unittest.TestCase):
    def test_entete_et_epoques_rinex(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "a.rnx"
            texte = rinex("TLSE00FRA", "LEIAR25.R4      LEIT", 1.053, dt.datetime(2026, 10, 26), 4)
            # Un événement (drapeau 4) n'est pas une époque de mesure.
            f.write_text(texte + "> 2026 10 26 00 02  0.0000000  4  1\n", encoding="utf-8")
            h = ldb.entete_rinex(f)
            e = ldb.epoques_rinex(f)
        self.assertEqual((h["repere"], h["recepteur"], h["antenne"]), ("TLSE00FRA", "SEPT POLARX5", "LEIAR25.R4      LEIT"))
        self.assertEqual(h["delta_hen"], [1.053, 0.0, 0.0])
        self.assertEqual((h["version"], h["intervalle"]), (3.04, 30.0))
        self.assertEqual(h["types"]["E"], ["C1C", "L1C", "C5Q", "L5Q"])
        t0 = ldb.secondes_gps(dt.datetime(2026, 10, 26))
        self.assertEqual(e, [t0, t0 + 30, t0 + 60, t0 + 90])

    def test_calibrations_d_antenne(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "a.atx"
            f.write_text(ANTEX, encoding="utf-8")
            types = ldb.types_antex(f)
        # Ni la calibration individuelle (numéro de série) ni l'antenne satellite ne comptent.
        self.assertEqual(types, {"LEIAR25.R4      LEIT", "TRM59800.00     NONE"})
        self.assertEqual(ldb.calibration("LEIAR25.R4      LEIT", types), "exacte")
        self.assertEqual(ldb.calibration("TRM59800.00", types), "exacte")  # radôme vide = NONE
        self.assertEqual(ldb.calibration("TRM59800.00     SCIS", types), "sans radôme")
        self.assertEqual(ldb.calibration("LEIAR25.R4      NONE", types), "absente")
        self.assertEqual(ldb.calibration("", types), "absente")

    def test_telechargement_premiere_adresse_qui_repond(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / "nav.rnx.gz").write_bytes(gzip.compress(b"NAV\n"))
            vus = []
            dest = d / "out" / "brdc.rnx"
            source = ldb.telecharger([(d / "absent.rnx").as_uri(), (d / "nav.rnx.gz").as_uri()], str(dest), vus.append)
            self.assertEqual(source, (d / "nav.rnx.gz").as_uri())
            self.assertEqual(dest.read_bytes(), b"NAV\n")  # décompressé
            self.assertEqual(len(vus), 2)
            self.assertEqual(ldb.telecharger(["file:///nulle/part"], str(dest), vus.append), "déjà présent")
            self.assertIsNone(ldb.telecharger([(d / "absent.rnx").as_uri()], str(d / "out" / "x"), vus.append))
            self.assertFalse((d / "out" / "x").exists())

    def test_hatanaka_sans_module_dit_quoi_installer(self):
        try:
            import hatanaka  # noqa: F401
        except ImportError:
            with self.assertRaises(RuntimeError) as e:
                ldb.decompresser(b"3.0  COMPACT RINEX FORMAT\n", "x.crx")
            self.assertIn("hatanaka", str(e.exception))


class Moteurs(unittest.TestCase):
    def test_configuration_mrtklib(self):
        t = ldb.conf_mrtk(RTK_TOML, "statique", "E", "longue", "/d/igs20.atx")
        for attendu in ('mode = "static"\n', "dynamics = false\n", 'frequency = "l1+2+3"\n',
                        "rover_enabled = false\n", 'ionosphere = "est-stec"\n', 'troposphere = "est-ztd"\n',
                        'receiver_atx = "/d/igs20.atx"\n', 'systems = ["Galileo"]\n', 'mode = "fix-and-hold"\n'):
            self.assertIn(attendu, t)
        self.assertNotIn("signals =", t)
        self.assertIn('satellite_atx = ""', t)
        t = ldb.conf_mrtk(RTK_TOML, "cinematique", "G,E", "courte", None)
        for attendu in ('mode = "kinematic"\n', 'ionosphere = "brdc"\n', 'troposphere = "saas"\n',
                        'receiver_atx = ""\n', 'systems = ["GPS", "Galileo"]\n'):
            self.assertIn(attendu, t)
        # Une configuration d'exemple qui a changé de forme arrête le banc.
        with self.assertRaises(ValueError):
            ldb.conf_mrtk(RTK_TOML.replace("rover_enabled = true\n", ""), "statique", "G", "courte", None)
        self.assertEqual((ldb.profil_mrtk(9.0, 20), ldb.profil_mrtk(57.0, 20)), ("courte", "longue"))

    @unittest.skipIf(os.name == "nt", "le faux moteur est un script Unix")
    def test_binaire_trop_ancien_reconnu(self):
        with tempfile.TemporaryDirectory() as d:
            vieux = Path(d) / "gnss-ppp"
            vieux.write_text("#!%s\nimport sys\nsys.exit('option inconnue : --base-obs')\n" % sys.executable)
            vieux.chmod(vieux.stat().st_mode | stat.S_IXUSR)
            self.assertIn("trop ancien", ldb.verifier_moteur(str(vieux)))
            self.assertIn("introuvable", ldb.verifier_moteur(str(Path(d) / "absent")))


class Mesures(unittest.TestCase):
    def test_centiles(self):
        self.assertEqual(ldb.centile([], 50), None)
        self.assertEqual(ldb.centile([3, 1, 2], 50), 2)
        self.assertAlmostEqual(ldb.centile([0, 10], 95), 9.5)
        # Une valeur aberrante sur onze ne change pas la dispersion robuste.
        self.assertAlmostEqual(ldb.dispersion_robuste([0.0] * 5 + [0.001] * 5 + [5.0]), 1.4826 * 0.001)

    def test_session_puis_regroupement(self):
        ref = B
        lat, lon, _ = ldb.ecef_to_llh(*ref)
        haut = (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))

        def pos(dh):
            return tuple(r + dh * u for r, u in zip(ref, haut))

        # 8 époques attendues, 6 positions : 2 flottantes, puis 4 fixées dont une à 30 cm trop haut.
        rows = [(100 + 30 * k, *pos(dh), fx) for k, (dh, fx) in enumerate(
            [(0.5, False), (0.2, False), (0.012, True), (0.30, True), (0.010, True), (0.008, True)])]
        err = ldb.ecarts(rows, ref)
        self.assertAlmostEqual(err[3][3], 0.30, places=6)
        self.assertAlmostEqual(math.hypot(err[3][1], err[3][2]), 0.0, places=6)
        s = ldb.mesurer_session(err, 100, 8, 0.05, 0.10)
        self.assertEqual((s["attendues"], s["solutions"], s["fixees"], s["fausses"]), (8, 6, 4, 1))
        self.assertEqual((s["premiere_fixation_s"], s["premiere_fixation_fausse"]), (60, False))
        vide = ldb.mesurer_session([], 100, 8, 0.05, 0.10)
        self.assertEqual((vide["fixees"], vide["premiere_fixation_s"], vide["premiere_fixation_fausse"]), (0, None, False))
        fausse_d_abord = ldb.mesurer_session(err[3:], 100, 8, 0.05, 0.10)
        self.assertTrue(fausse_d_abord["premiere_fixation_fausse"])
        r = ldb.regrouper([s, vide], [(e, n, u) for _, e, n, u, fx in err if fx])
        self.assertEqual((r["sessions"], r["sessions_sans_fixation"], r["epoques_attendues"]), (2, 1, 16))
        self.assertAlmostEqual(r["taux_fixation"], 4 / 16)  # une session sans position pèse dans le taux
        self.assertAlmostEqual(r["taux_fausses"], 1 / 4)
        self.assertEqual((r["premiere_fixation_mediane_s"], r["premiere_fixation_max_s"]), (60, 60))
        # Biais = médiane : la fausse fixation à 30 cm ne le déplace pas ; le maximum la montre.
        self.assertAlmostEqual(r["biais_haut_m"], 0.011, places=6)
        self.assertLess(r["dispersion_haut_m"], 0.005)
        self.assertAlmostEqual(r["max_haut_m"], 0.30, places=6)
        self.assertLess(r["biais_plan_m"], 1e-6)
        sans = ldb.regrouper([vide], [])
        self.assertEqual((sans["taux_fixation"], sans["taux_fausses"]), (0.0, None))
        self.assertNotIn("biais_haut_m", sans)


@unittest.skipIf(os.name == "nt", "les faux moteurs sont des scripts Unix")
class BoutEnBout(unittest.TestCase):
    """Tout le banc sur des fichiers fabriqués et de faux moteurs."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        d = self.d = Path(self._tmp.name)
        src = d / "source"
        (src / "mrtklib" / "conf" / "benchmark").mkdir(parents=True)
        (src / "mrtklib" / "conf" / "benchmark" / "rtk.toml").write_text(RTK_TOML, encoding="utf-8")
        debut = dt.datetime(2026, 10, 26)
        # AAAA et BBBB : 4 h complètes. CCCC : la première heure seulement, antenne non calibrée.
        (src / "AAAA00FRA.rnx").write_text(rinex("AAAA", "LEIAR25.R4      LEIT", 1.053, debut, 480), encoding="utf-8")
        (src / "BBBB00FRA.rnx").write_text(rinex("BBBB", "TRM59800.00     NONE", 0.0, debut, 480), encoding="utf-8")
        (src / "CCCC00FRA.rnx").write_text(rinex("CCCC", "ANTENNE INCONNUE", 0.5, debut, 120), encoding="utf-8")
        (src / "brdc.rnx.gz").write_bytes(gzip.compress(b"     3.04           N: GNSS NAV DATA\n"))
        (src / "igs20.atx").write_text(ANTEX, encoding="utf-8")
        # Le SINEX de la semaine 2442 n'existe pas encore : celui de la semaine 2441 sert. CCCC n'y
        # est pas : elle vient du second SINEX, dont la position de BBBB (fausse) ne doit pas servir.
        (src / "EUR_2441.snx").write_text(sinex([("AAAA", A), ("BBBB", B)]), encoding="utf-8")
        (src / "IGS_2026299.snx").write_text(sinex([("BBBB", A), ("CCCC", C)], "26:299:00000"), encoding="utf-8")
        u = src.as_uri()
        self.catalogue = d / "catalogue.json"
        self.catalogue.write_text(json.dumps({
            "jours": ["2026-299"],
            "paires": [
                {"base": "AAAA00FRA", "rover": "CCCC00FRA", "classe_km": 60, "km_approx": 60},
                {"base": "AAAA00FRA", "rover": "BBBB00FRA", "classe_km": 10, "km_approx": 9},
                {"base": "AAAA00FRA", "rover": "DDDD00FRA", "classe_km": 30, "km_approx": 30},
            ],
            "remplacantes": [{"nom": "retour", "base": "BBBB00FRA", "rover": "AAAA00FRA", "classe_km": 10}],
            "sources": {"obs": [u + "/ailleurs/{station}.rnx", u + "/{station}.rnx"],
                        "nav": [u + "/brdc.rnx.gz"], "atx": [u + "/igs20.atx"],
                        "snx": [[u + "/EUR_{semaine}.snx"], [u + "/IGS_{aaaa}{jjj}.snx"]]},
        }), encoding="utf-8")
        for nom, texte in (("gnss-ppp", FAUX_GNSS), ("mrtk", FAUX_MRTK)):
            f = d / nom
            f.write_text(texte.replace("{python}", sys.executable), encoding="utf-8")
            f.chmod(f.stat().st_mode | stat.S_IXUSR)
        self._env = dict(os.environ)
        os.environ.update({"GNSS_PPP": str(d / "gnss-ppp"), "MRTK": str(d / "mrtk"),
                           "MRTKLIB_SRC": str(src / "mrtklib"), "MOTEUR_COMMIT": "abc1234",
                           "FAUX_ROVER": "%.4f,%.4f,%.4f" % B})
        os.environ.pop("MRTK_CONF", None)

    def tearDown(self):
        os.environ.clear()
        os.environ.update(self._env)
        self._tmp.cleanup()

    def lancer(self, *args):
        import contextlib
        import io

        sortie = io.StringIO()
        with contextlib.redirect_stdout(sortie), contextlib.redirect_stderr(sortie):
            code = ldb.main(list(args) + ["--catalogue", str(self.catalogue), "--work", str(self.d / "work")])
        return code, sortie.getvalue()

    def test_tout_le_banc(self):
        code, sortie = self.lancer("tout", "--session-h", "1", "--sessions-max", "4", "--taches", "2")
        self.assertEqual(code, 0, sortie)
        work = self.d / "work"
        prep = (work / "preparation.md").read_text(encoding="utf-8")
        self.assertIn("| AAAA00FRA | SEPT POLARX5 | LEIAR25.R4 LEIT | exacte | 1.0530 | 480 "
                      "| oui (EUR_2441.snx, 26:299:43200) | rien |", prep)
        self.assertIn("| oui (IGS_2026299.snx, 26:299:00000) |", prep)  # CCCC, par le second SINEX
        self.assertIn("antenne « ANTENNE INCONNUE » : calibration absente", prep)
        self.assertIn("| AAAA → BBBB | 10 km | 9.0 | -50 | oui | rien |", prep)
        self.assertIn("| AAAA → DDDD | 30 km | — | — | **non** |", prep)
        self.assertIn("rover DDDD : RINEX introuvable", prep)
        self.assertIn("EUR_2441.snx", prep)

        res = json.loads((work / "resultat.json").read_text(encoding="utf-8"))
        self.assertEqual(res["moteurs"]["gnss_engine_commit"], "abc1234")
        self.assertEqual(res["moteurs"]["mrtklib"], "MRTKLIB ver.9.9.9 git abcdef0")
        self.assertEqual(res["erreurs"], {})
        # CCCC n'a qu'une heure de mesures : trois des quatre sessions de sa paire sont écartées.
        self.assertEqual(res["sessions_ecartees"], {"AAAA-CCCC 2026-299": 3})
        # 2 paires calculables × 2 modes × 3 jeux de constellations, rangés par mode puis distance.
        lignes = res["resultats"]
        self.assertEqual(len(lignes), 12)
        self.assertEqual([(l["paire"], l["systemes"]) for l in lignes[:6]],
                         [("AAAA-BBBB", "G"), ("AAAA-BBBB", "E"), ("AAAA-BBBB", "G,E"),
                          ("AAAA-CCCC", "G"), ("AAAA-CCCC", "E"), ("AAAA-CCCC", "G,E")])
        self.assertEqual({l["mode"] for l in lignes[:6]}, {"statique"})
        courte = lignes[0]
        self.assertAlmostEqual(courte["km"], 9.0, delta=0.1)
        self.assertEqual((courte["profil_mrtk"], lignes[3]["profil_mrtk"]), ("courte", "longue"))
        self.assertEqual(courte["signaux_gnss_engine"], ["G1C G2W"])
        g, m = courte["gnss_engine"], courte["mrtklib"]
        # 4 sessions de 120 époques ; gnss-ppp : 117 fixées par session, dont une fausse en GPS seul.
        self.assertEqual((g["sessions"], g["epoques_attendues"], g["fixees"], g["fausses_fixations"]), (4, 480, 468, 4))
        self.assertAlmostEqual(g["taux_fixation"], 468 / 480)
        self.assertEqual((g["premiere_fixation_mediane_s"], g["sessions_premiere_fixation_fausse"]), (90, 0))
        self.assertAlmostEqual(g["biais_plan_m"], 0.002, delta=2e-4)
        self.assertAlmostEqual(g["max_haut_m"], 0.20 * math.sin(math.radians(43.6)), delta=0.01)
        self.assertEqual(lignes[1]["gnss_engine"]["fausses_fixations"], 0)  # Galileo seul
        # mrtk : une position par minute, donc la moitié des époques au mieux, fixée dès la 2e.
        self.assertEqual((m["solutions"], m["fixees"], m["fausses_fixations"]), (240, 236, 0))
        self.assertAlmostEqual(m["taux_fixation"], 236 / 480)
        self.assertEqual(m["premiere_fixation_mediane_s"], 60)
        self.assertAlmostEqual(m["biais_plan_m"], 0.01 * math.cos(math.radians(43.6)), delta=1e-3)
        # La paire à CCCC est mesurée contre la position publiée de CCCC : les faux moteurs, qui
        # sortent celle de BBBB, sont donc à des dizaines de kilomètres, tout en fausses fixations.
        self.assertEqual(lignes[3]["gnss_engine"]["sessions"], 1)
        self.assertEqual(lignes[3]["gnss_engine"]["fausses_fixations"], 117)
        self.assertEqual(lignes[3]["gnss_engine"]["sessions_premiere_fixation_fausse"], 1)

        md = (work / "resultat.md").read_text(encoding="utf-8")
        self.assertIn("gnss-engine : commit `abc1234` ; MRTKLIB : MRTKLIB ver.9.9.9 git abcdef0", md)
        self.assertIn("| AAAA-BBBB | 9.0 | G | gnss-engine | 98 % | 4 (1 %) | 1.5 / 1.5 | 0 / 0 / 4 |", md)
        self.assertIn("| AAAA-BBBB | 9.0 | G | MRTKLIB (courte) | 49 % | 0 (0 %) | 1.0 / 1.0 | 0 / 0 / 4 |", md)
        self.assertIn("## Mode cinematique", md)
        self.assertIn("- AAAA-DDDD, jour 2026-299 : rover DDDD : RINEX introuvable", md)
        self.assertLess(md.index("| AAAA-BBBB |"), md.index("| AAAA-CCCC |"))
        self.assertIn("Sessions écartées faute d'époques communes aux deux fichiers : AAAA-CCCC 2026-299 (3).", md)
        # Les options passées aux moteurs : position publiée de la base, fenêtre, mode, ANTEX.
        journal = (work / "cas" / "AAAA-BBBB" / "2026-299" / "cinematique" / "G_E" / "s01" / "gnss.log").read_text()
        self.assertIn("--base-pos %.4f,%.4f,%.4f" % A, journal)
        self.assertIn("--systems G,E --elev 15 --q 1500 --start %d --end %d" % (
            2442 * 604800 + 86400 + 3600, 2442 * 604800 + 86400 + 7199), journal)
        self.assertIn("antennes.atx", journal)
        journal = (work / "cas" / "AAAA-BBBB" / "2026-299" / "statique" / "E" / "s01" / "mrtk.log").read_text()
        self.assertIn("mrtk-statique-E-courte.toml -ts 2026/10/26 01:00:00 -te 2026/10/26 01:59:59 -r %.4f" % A[0], journal)
        self.assertTrue(journal.rstrip().endswith("BBBB00FRA.rnx %s %s" % (
            work / "donnees" / "2026-299" / "AAAA00FRA.rnx", work / "donnees" / "2026-299" / "brdc.rnx")))

        # Résumé seul, avec d'autres seuils, sans relancer les moteurs ni relire leur configuration :
        # les cas sont ceux du calcul (sessions d'une heure), quelles que soient les options de durée.
        os.environ["GNSS_PPP"] = os.environ["MRTK"] = os.environ["MRTKLIB_SRC"] = "/nulle/part"
        code, sortie = self.lancer("resumer", "--seuil-h", "0.5", "--seuil-v", "0.5", "--modes", "statique",
                                   "--systemes", "G")
        self.assertEqual(code, 0, sortie)
        res = json.loads((work / "resultat.json").read_text(encoding="utf-8"))
        self.assertEqual(len(res["resultats"]), 2)
        self.assertEqual(res["resultats"][0]["gnss_engine"]["sessions"], 4)
        self.assertEqual(res["resultats"][0]["gnss_engine"]["fausses_fixations"], 0)
        self.assertEqual(res["moteurs"]["gnss_engine_commit"], "abc1234")
        self.assertEqual(res["reglages"]["session_h"], 1.0)
        self.assertEqual(res["sessions_ecartees"], {"AAAA-CCCC 2026-299": 3})
        # Calcul d'une seule paire sur une préparation plus large : les autres ne sont pas relancées.
        os.environ.update({"GNSS_PPP": str(self.d / "gnss-ppp"), "MRTK": str(self.d / "mrtk"),
                           "MRTKLIB_SRC": str(self.d / "source" / "mrtklib")})
        self.catalogue.write_text(self.catalogue.read_text(encoding="utf-8").replace("ailleurs", "nulle-part"))
        code, sortie = self.lancer("calculer", "--paire", "AAAA-BBBB", "--session-h", "2", "--modes", "statique",
                                   "--systemes", "E")
        self.assertEqual(code, 0, sortie)
        res = json.loads((work / "resultat.json").read_text(encoding="utf-8"))
        self.assertEqual([(l["paire"], l["gnss_engine"]["sessions"]) for l in res["resultats"]], [("AAAA-BBBB", 2)])
        # Les fichiers d'essai ne couvrent que 4 h : 10 des 12 sessions de 2 h du jour sont vides.
        self.assertEqual(res["sessions_ecartees"], {"AAAA-BBBB 2026-299": 10})

    def test_resume_sans_calcul_prealable(self):
        code, sortie = self.lancer("resumer")
        self.assertEqual(code, 1)
        self.assertIn("lancer d'abord l'étape « preparer »", sortie)
        self.assertEqual(self.lancer("preparer")[0], 0)
        code, sortie = self.lancer("resumer")
        self.assertEqual(code, 1)
        self.assertIn("rien n'a encore été calculé", sortie)

    def test_telechargements_illisibles_ecartes(self):
        # Une archive qui répond par une page d'erreur au lieu du fichier : rien n'est calculé
        # avec, et le fichier n'est pas gardé (le passage suivant réessaiera).
        src = self.d / "source"
        (src / "CCCC00FRA.rnx").write_text("<html>404 Not Found</html>\n", encoding="utf-8")
        (src / "EUR_2442.snx").write_text("<html>503</html>\n", encoding="utf-8")
        (src / "EUR_2441.snx").unlink()
        (src / "IGS_2026299.snx").unlink()
        code, sortie = self.lancer("preparer")
        self.assertEqual(code, 0, sortie)
        self.assertIn("rover CCCC : fichier illisible (pas un RINEX), écarté", sortie)
        self.assertIn("SINEX illisible, écarté", sortie)
        self.assertIn("Coordonnées publiées : **aucune**", sortie)
        self.assertIn("| AAAA → BBBB | 10 km | — | — | **non** |", sortie)
        jour = self.d / "work" / "donnees" / "2026-299"
        self.assertFalse((jour / "CCCC00FRA.rnx").exists())
        self.assertFalse((jour / "reference.snx").exists())
        self.assertTrue((jour / "AAAA00FRA.rnx").exists())
        # Sans aucune paire calculable, le banc le dit et s'arrête.
        code, sortie = self.lancer("tout")
        self.assertEqual(code, 1)
        self.assertIn("aucun cas calculable", sortie)

    def test_remplacante_seulement_si_nommee_et_moteur_trop_ancien(self):
        code, sortie = self.lancer("preparer", "--paire", "retour")
        self.assertEqual(code, 0, sortie)
        self.assertIn("| BBBB → AAAA | 10 km | 9.0 | +50 | oui |", sortie)
        self.assertNotIn("CCCC", sortie)
        with self.assertRaises(ValueError):
            self.lancer("preparer", "--paire", "inconnue")
        # Un gnss-ppp qui ne connaît pas `ppk --base-obs` arrête le banc avant tout calcul.
        vieux = self.d / "vieux"
        vieux.write_text("#!%s\nimport sys\nsys.exit('option inconnue : --base-obs')\n" % sys.executable)
        vieux.chmod(vieux.stat().st_mode | stat.S_IXUSR)
        os.environ["GNSS_PPP"] = str(vieux)
        code, sortie = self.lancer("tout", "--paire", "retour")
        self.assertEqual(code, 3)
        self.assertIn("trop ancien", sortie)
        self.assertFalse((self.d / "work" / "resultat.json").exists())


if __name__ == "__main__":
    unittest.main()
