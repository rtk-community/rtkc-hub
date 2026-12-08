#!/usr/bin/env python3
"""Essais de coeur.py sans moteur ni simulateur : `gnss-net` et `gnss-sim` sont remplacés par de
petits scripts qui écrivent un bilan fabriqué à la main.

  python3 -m unittest discover -s bench/reseau -p "test_*.py"
"""
import contextlib
import copy
import io
import json
import os
import stat
import tempfile
import unittest
from pathlib import Path

import coeur


def lien(a, b, km, sat_epoques=1000, large=800, etroite=700, fermes=650, premiere=600.0, triangle=True):
    return {"a": a, "b": b, "km": km, "dh_m": 12.0, "signals": "G 1C+2W, E 1C+5Q", "in_triangle": triangle,
            "wl_pct": 100.0 * large / sat_epoques, "nl_pct": 100.0 * etroite / sat_epoques,
            "closed_pct": 100.0 * fermes / sat_epoques,
            "stats": {"epochs": 120, "sat_epochs": sat_epoques, "wl_sat_epochs": large, "nl_sat_epochs": etroite,
                      "closed_sat_epochs": fermes, "first_wl_s": 360.0, "first_nl_s": premiere, "wl_fixed": 20,
                      "nl_fixed": 18, "slips": 1, "wl_released": 0, "nl_released": 2, "closure_resets": 0,
                      "nl_refusals": {"ratio": 3}}}


def bilan(verite=True, **change):
    """Bilan de gnss-net d'un triangle et d'une liaison isolée."""
    b = {"format": "gnss-net/1", "epochs": 121, "interval_s": 30.0, "antennas_applied": False, "notes": [],
         "links": [lien("TLSE", "TLSG", 1.3), lien("TLSE", "TLMF", 8.7), lien("TLSG", "TLMF", 9.3),
                   lien("LROC", "CHIZ", 62.8, fermes=0, triangle=False)],
         "triangles": [{"stations": ["TLSE", "TLSG", "TLMF"], "km": [1.3, 9.3, 8.7], "wl_checked": 900,
                        "wl_failed": 0, "nl_checked": 800, "nl_failed": 0}],
         "closure": {"wl_checked": 900, "wl_failed": 0, "nl_checked": 800, "nl_failed": 0, "events": 0},
         "truth": None,
         "cost": {"stations": 5, "links": 4, "triangles": 1, "ms_per_epoch": 0.2, "us_per_link_epoch": 40.0,
                  "core_share_pct": 0.01, "rss_before_mb": 50.0, "rss_after_mb": 50.5, "rss_peak_mb": 80.0}}
    if verite:
        b["truth"] = {"wl_checked": 2000, "wl_wrong": 0, "nl_checked": 2000, "nl_wrong": 0, "corrections": 2000,
                      "iono_rms_m": 0.011, "iono_max_m": 0.06, "iono_max_sigma": 2.6, "iono_chi2": 0.45,
                      "iono_truth_rms_m": 0.05, "nondisp_rms_m": 0.016, "nondisp_max_m": 0.09,
                      "nondisp_max_sigma": 2.7, "nondisp_chi2": 0.44, "nondisp_truth_rms_m": 0.14}
    for chemin, valeur in change.items():
        cible = b
        cles = chemin.split("__")
        for c in cles[:-1]:
            cible = cible[c]
        cible[cles[-1]] = valeur
    return b


def programme(dossier, nom, corps):
    """Faux programme : un script Python exécutable."""
    p = Path(dossier) / nom
    p.write_text("#!/usr/bin/env python3\nimport json, os, sys\n" + corps, encoding="utf-8")
    p.chmod(p.stat().st_mode | stat.S_IEXEC)
    return str(p)


# Faux gnss-net : écrit le bilan de $BILAN à l'endroit de --json ; hors de la fenêtre $FENETRE
# (secondes GPS « début,fin »), renonce comme le vrai quand il n'y a pas de mesures.
FAUX_NET = """
a = sys.argv[1:]
opt = lambda n: a[a.index(n) + 1] if n in a else None
with open(os.environ["JOURNAL"], "a") as f:
    f.write(json.dumps(a) + "\\n")
fen = os.environ.get("FENETRE")
if fen and opt("--start"):
    d, f_ = (float(x) for x in fen.split(","))
    if float(opt("--start")) < d or float(opt("--start")) > f_:
        print("gnss-net : moins de deux bases utilisables : []", file=sys.stderr)
        sys.exit(2)
b = json.load(open(os.environ["BILAN"]))
json.dump(b, open(opt("--json"), "w"))
print("gnss-net : %d bases" % b["cost"]["stations"], file=sys.stderr)
sys.exit(0 if b.get("truth") is None or not (b["truth"]["wl_wrong"] or b["truth"]["nl_wrong"]) else 1)
"""

# Faux gnss-sim network : crée les fichiers que coeur.py passe à gnss-net.
FAUX_SIM = """
d = sys.argv[2]
for n in ("B001.obs", "B002.obs", "B003.obs", "ROV1.obs", "brdc.nav", "truth.json", "coordonnees.csv"):
    open(os.path.join(d, n), "w").close()
"""


class Environnement:
    """Dossier temporaire avec les faux programmes, branchés par les variables d'environnement."""

    def __init__(self, essai, b):
        self.tmp = tempfile.TemporaryDirectory()
        essai.addCleanup(self.tmp.cleanup)
        self.d = Path(self.tmp.name)
        self.journal = self.d / "appels.txt"
        (self.d / "bilan.json").write_text(json.dumps(b), encoding="utf-8")
        env = {"GNSS_NET": programme(self.d, "gnss-net", FAUX_NET), "GNSS_SIM": programme(self.d, "gnss-sim", FAUX_SIM),
               "BILAN": str(self.d / "bilan.json"), "JOURNAL": str(self.journal)}
        avant = {k: os.environ.get(k) for k in list(env) + ["FENETRE"]}
        os.environ.update(env)
        os.environ.pop("FENETRE", None)

        def remettre():
            for k, v in avant.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
        essai.addCleanup(remettre)

    def appels(self):
        return [json.loads(l) for l in self.journal.read_text().splitlines()] if self.journal.exists() else []


class Acceptation(unittest.TestCase):
    def test_juger(self):
        self.assertEqual(coeur.juger(bilan()), [])
        self.assertEqual(coeur.juger(bilan(verite=False)), ["pas de vérité dans le bilan"])
        cas = [({"truth__nl_wrong": 1}, "entiers faux"), ({"closure__nl_failed": 2}, "fermetures non nulles"),
               ({"closure__events": 1}, "fermetures non nulles"), ({"closure__nl_checked": 0}, "aucune fermeture"),
               ({"truth__corrections": 10}, "trop peu de corrections"), ({"truth__iono_max_sigma": 6.0}, "ionosphère"),
               ({"truth__iono_rms_m": 0.02}, "ionosphère"), ({"truth__nondisp_chi2": 2.0}, "non dispersive")]
        for change, attendu in cas:
            raisons = coeur.juger(bilan(**change))
            self.assertEqual(len(raisons), 1, change)
            self.assertIn(attendu, raisons[0])
        b = bilan()
        b["links"][0]["stats"]["first_nl_s"] = None
        self.assertIn("jamais fixée", coeur.juger(b)[0])

    @unittest.skipIf(os.name == "nt", "faux programmes en scripts")
    def test_simule(self):
        env = Environnement(self, bilan())
        with contextlib.redirect_stdout(io.StringIO()) as sortie, contextlib.redirect_stderr(io.StringIO()):
            code = coeur.main(["simule", "--work", str(env.d / "w"), "--scenario", "triangle-30",
                               "--scenario", "sauts-de-cycle"])
        self.assertEqual(code, 0)
        texte = sortie.getvalue()
        self.assertIn("essai simulé : réussi", texte)
        self.assertEqual(texte.count("| accepté |"), 2)
        self.assertIn("| triangle-30 | triangle de 30 km, journée calme | 5 / 4 / 1 | 1 à 63 | 0 sur 4000 |", texte)
        self.assertTrue((env.d / "w" / "acceptation.md").exists())
        appels = env.appels()
        self.assertEqual(len(appels), 2)
        # Les trois bases entrent dans le réseau, pas le rover ; la vérité est fournie.
        obs = [appels[0][i + 1] for i, x in enumerate(appels[0]) if x == "--obs"]
        self.assertEqual([os.path.basename(f) for f in obs], ["B001.obs", "B002.obs", "B003.obs"])
        self.assertIn("--truth", appels[0])
        # Un entier faux : refusé, code de sortie 1.
        (env.d / "bilan.json").write_text(json.dumps(bilan(truth__wl_wrong=3)), encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()) as sortie, contextlib.redirect_stderr(io.StringIO()):
            code = coeur.main(["simule", "--work", str(env.d / "w"), "--scenario", "triangle-30"])
        self.assertEqual(code, 1)
        self.assertIn("refusé : entiers faux : 3 (voie large), 0 (voie étroite)", sortie.getvalue())
        self.assertIn("ÉCHEC (1 scénario(s))", sortie.getvalue())

    @unittest.skipIf(os.name == "nt", "faux programmes en scripts")
    def test_cout(self):
        env = Environnement(self, bilan())
        with contextlib.redirect_stdout(io.StringIO()) as sortie, contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(coeur.main(["cout", "--work", str(env.d / "c"), "--bases", "10"]), 0)
        self.assertIn("| 5 | 4 | 1 | 121 | 0.20 | 40 | 0.01 % | 0.5 | 80 | 0 sur 4000 |", sortie.getvalue())

    def test_programme_absent(self):
        with tempfile.TemporaryDirectory() as d:
            b, code, err = coeur.gnss_net([], os.path.join(d, "b.json"), programme=os.path.join(d, "absent"))
        self.assertIsNone(b)
        self.assertEqual(code, 127)
        self.assertIn("introuvable", err)


class DonneesReelles(unittest.TestCase):
    def dossier(self, env, stations=("TLSE00FRA", "TLSG00FRA", "TLMF00FRA", "LROC00FRA", "CHIZ00FRA")):
        """Dossier du jeu 4 : preparation.json avec des chemins d'un autre ordinateur, et les fichiers."""
        work = env.d / "jeu4"
        donnees = work / "donnees" / "2026-299"
        donnees.mkdir(parents=True)
        prep = {"jours": {"2026-299": {"stations": {}}}}
        for k, s in enumerate(stations):
            (donnees / (s + ".rnx")).write_text("")
            prep["jours"]["2026-299"]["stations"][s] = {
                "obs": "/resultats/ailleurs/%s.rnx" % s, "publiee": {"xyz": [4.6e6 + k, 1.2e5, 4.4e6]}}
        (donnees / "brdc.rnx").write_text("")
        (work / "preparation.json").write_text(json.dumps(prep), encoding="utf-8")
        return work, prep

    def test_sessions(self):
        s = coeur.sessions("2026-299", 2.0)
        self.assertEqual(len(s), 12)
        # Le 26/10/2026 à 0 h : semaine GPS 2442, lundi.
        self.assertEqual(s[0][0], 2442 * 604800 + 86400)
        self.assertEqual(s[0][1], s[1][0] - 1)
        self.assertEqual(len(coeur.sessions("2026-299", 24)), 1)
        self.assertEqual(coeur.sessions("2026-299", 24)[0][1] - coeur.sessions("2026-299", 24)[0][0], 86399)

    def test_stations_du_jour(self):
        env = Environnement(self, bilan(verite=False))
        work, prep = self.dossier(env)
        del prep["jours"]["2026-299"]["stations"]["CHIZ00FRA"]["publiee"]
        os.remove(work / "donnees" / "2026-299" / "LROC00FRA.rnx")
        stations, ecartees = coeur.stations_du_jour(str(work), prep, "2026-299")
        self.assertEqual(sorted(stations), ["TLMF", "TLSE", "TLSG"])
        # Le chemin est celui du dossier, pas celui (d'un autre ordinateur) de preparation.json.
        self.assertEqual(stations["TLSE"]["obs"], str(work / "donnees" / "2026-299" / "TLSE00FRA.rnx"))
        self.assertEqual([c for c, _ in ecartees], ["CHIZ", "LROC"])
        seules, _ = coeur.stations_du_jour(str(work), prep, "2026-299", ["TLSE", "TLSG"])
        self.assertEqual(sorted(seules), ["TLSE", "TLSG"])

    @unittest.skipIf(os.name == "nt", "faux programmes en scripts")
    def test_reel(self):
        env = Environnement(self, bilan(verite=False))
        work, _ = self.dossier(env)
        debut = coeur.sessions("2026-299", 2.0)
        # Des mesures de 4 h à 8 h seulement : deux sessions calculées, dix sans mesures.
        os.environ["FENETRE"] = "%d,%d" % (debut[2][0], debut[3][0])
        with contextlib.redirect_stdout(io.StringIO()) as sortie, contextlib.redirect_stderr(io.StringIO()):
            code = coeur.main(["reel", "--work", str(work)])
        self.assertEqual(code, 0)
        md = (work / "reseau" / "resultat.md").read_text(encoding="utf-8")
        self.assertEqual(md + "\n", sortie.getvalue())
        self.assertIn("2 session(s) de 2 h, liaisons jusqu'à 150 km", md)
        self.assertIn("| Voie large | 1800 | 0 | 100,000 % |", md)
        self.assertIn("| Voie étroite | 1600 | 0 | 100,000 % |", md)
        self.assertIn("| TLSE-TLSG-TLMF | 1 / 9 / 9 | 2 | 1800 | 0 | 0 | 1600 | 0 | 0 |", md)
        self.assertIn("| TLSE-TLSG | 1.3 | 12 | G 1C+2W, E 1C+5Q | oui | 2 | 80,0 % | 70,0 % | 65,0 % | 6,0 | 10,0 | 0 | 2 | 0 / 4 | 0 |", md)
        self.assertIn("| LROC-CHIZ | 62.8 | 12 | G 1C+2W, E 1C+5Q | non |", md)
        self.assertIn("| 45 à 80 km | 1 | 80,0 % | 70,0 % | 10,0 | 0 sur 2 | 4 |", md)
        self.assertIn("- TLSE-TLSG : ratio insuffisant 6", md)
        self.assertIn("10 session(s) sans mesures", md)
        self.assertIn("Calibrations d'antennes non appliquées", md)
        self.assertNotIn("Erreur", md)
        appels = env.appels()
        self.assertEqual(len(appels), 12)
        a = appels[0]
        self.assertEqual(a[a.index("--max-km") + 1], "150")
        self.assertEqual(a[a.index("--start") + 1], "%d" % debut[0][0])
        self.assertEqual(a.count("--obs"), 5)
        self.assertNotIn("--atx", a)
        coords = (work / "reseau" / "2026-299" / "coordonnees.csv").read_text().splitlines()
        self.assertEqual(coords[0], "station,x,y,z")
        self.assertEqual(len(coords), 6)
        # « resumer » refait les mêmes tableaux sans relancer le calcul.
        with contextlib.redirect_stdout(io.StringIO()) as sortie:
            self.assertEqual(coeur.main(["resumer", "--work", str(work)]), 0)
        self.assertEqual(sortie.getvalue(), md + "\n")
        self.assertEqual(len(env.appels()), 12)
        # Avec un ANTEX dans le dossier, il est passé ; un sous-ensemble de stations aussi.
        (work / "donnees" / "antennes.atx").write_text("")
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            coeur.main(["reel", "--work", str(work), "--stations", "tlse,tlsg,tlmf", "--session-h", "24",
                        "--max-km", "50"])
        a = env.appels()[-1]
        self.assertIn("--atx", a)
        self.assertEqual(a.count("--obs"), 3)
        self.assertEqual(a[a.index("--max-km") + 1], "50")

    def test_sans_preparation(self):
        with tempfile.TemporaryDirectory() as d, self.assertRaises(SystemExit) as e:
            coeur.reel(d)
        self.assertIn("lignes-de-base.sh preparer", str(e.exception))

    def test_resumer_fermetures_non_nulles_et_sessions_jamais_fixees(self):
        b1 = bilan(verite=False)
        b2 = copy.deepcopy(b1)
        b2["triangles"][0].update(wl_failed=3, nl_failed=8)
        b2["links"][3]["stats"].update(first_nl_s=None, nl_sat_epochs=0, closure_resets=5)
        r = coeur.resumer([{"jour": "j", "session": "s00", "bilan": b1}, {"jour": "j", "session": "s01", "bilan": b2}])
        self.assertEqual(r["fermeture"]["large_non_fermes"], 3)
        self.assertAlmostEqual(r["fermeture"]["etroite_fermes_pct"], 100.0 * (1600 - 8) / 1600)
        loin = r["liaisons"][-1]
        self.assertEqual((loin["a"], loin["jamais_etroite"], loin["reprises_fermeture"]), ("LROC", 1, 5))
        self.assertEqual(loin["premiere_etroite_s"], 600.0)
        self.assertAlmostEqual(loin["etroite_pct"], 35.0)
        self.assertEqual([c["liaisons"] for c in r["classes"]], [1, 2, 1])
        md = coeur.resultat_md({"commit": "abc", "reglages": {"session_h": 2, "max_km": 150, "elev": 10, "systemes": "G,E"},
                                "passages": [1, 2], "ecartees": [("j", "GRAS", "RINEX absent")], "erreurs": ["panne"],
                                "resume": r})
        self.assertIn("| Voie étroite | 1600 | 8 | 99,500 % |", md)
        self.assertIn("- j, GRAS : RINEX absent.", md)
        self.assertIn("- **Erreur** : panne.", md)

    def test_resumer_groupes_sans_majorite(self):
        # Un bilan d'avant le 13/11/2026 (sans les clés) et un bilan avec des groupes sans majorité :
        # comptés à part, par constellation, jamais dans les contrôles ni dans les non fermés.
        b1 = bilan(verite=False)
        b2 = copy.deepcopy(b1)
        b2["triangles"][0].update(wl_no_majority=12, nl_no_majority=3, no_majority={"G": [9, 3], "E": [3, 0]})
        b2["triangles"][0].update(wl_too_few=7, nl_too_few=4, too_few={"G": [2, 4], "E": [5, 0]})
        b3 = copy.deepcopy(b1)
        b3["triangles"][0].update(wl_no_majority=5, nl_no_majority=0, no_majority={"G": [5, 0]})
        r = coeur.resumer([{"jour": "j", "session": "s%02d" % i, "bilan": b} for i, b in enumerate((b1, b2, b3))])
        f = r["fermeture"]
        self.assertEqual((f["large_sans_majorite"], f["etroite_sans_majorite"]), (17, 3))
        self.assertEqual(f["sans_majorite"], {"E": [3, 0], "G": [14, 3]})
        self.assertEqual((f["large_non_fermes"], f["large_controles"]), (0, 2700))
        md = coeur.resultat_md({"commit": "abc", "reglages": {"session_h": 2, "max_km": 150, "elev": 10, "systemes": "G,E"},
                                "passages": [1, 2, 3], "ecartees": [], "erreurs": [], "resume": r})
        self.assertEqual((f["large_trop_peu"], f["etroite_trop_peu"]), (7, 4))
        self.assertEqual(f["trop_peu"], {"E": [5, 0], "G": [2, 4]})
        self.assertIn("| Voie large | 2700 | 0 | 100,000 % | 0 | 17 : E 3, G 14 | 7 : E 5, G 2 |", md)
        self.assertIn("| Voie étroite | 2400 | 0 | 100,000 % | 0 | 3 : E 0, G 3 | 4 : E 0, G 4 |", md)
        self.assertIn("| TLSE-TLSG-TLMF | 1 / 9 / 9 | 3 | 2700 | 0 | 0 | 2400 | 0 | 0 | 17 | 3 | 7 | 4 |", md)
        self.assertEqual(coeur._trop_peu({}, 1), "0")
        # Sans la clé (ancien résumé relu par « resumer ») : zéro, sans détail.
        self.assertEqual(coeur._sans_majorite({}, 0), "0")

    def test_resumer_triangles_non_comparables(self):
        # Un bilan d'avant le 12/11/2026 (sans les clés) et un bilan où un côté du triangle prend
        # une autre paire de fréquences : comptés à part, jamais dans les non fermés.
        b1 = bilan(verite=False)
        b2 = copy.deepcopy(b1)
        b2["triangles"][0].update(wl_incomparable=40, nl_incomparable=30)
        b2["band_plan"] = {"G": [1, 2]}
        b2["l2_plan"] = "W"
        r = coeur.resumer([{"jour": "j", "session": "s00", "bilan": b1}, {"jour": "j", "session": "s01", "bilan": b2}])
        f = r["fermeture"]
        self.assertEqual((f["large_non_comparables"], f["etroite_non_comparables"], f["large_non_fermes"]), (40, 30, 0))
        self.assertEqual(r["paires_du_reseau"], ["G 1+2"])
        md = coeur.resultat_md({"commit": "abc", "reglages": {"session_h": 2, "max_km": 150, "elev": 10, "systemes": "G,E"},
                                "passages": [1, 2], "ecartees": [], "erreurs": [], "resume": r})
        self.assertIn("| Voie large | 1800 | 0 | 100,000 % | 40 |", md)
        self.assertIn("| TLSE-TLSG-TLMF | 1 / 9 / 9 | 2 | 1800 | 0 | 40 | 1600 | 0 | 30 |", md)
        self.assertIn("par constellation : G 1+2. Code GPS L2 du réseau : L2W.", md)
        self.assertEqual(r["code_l2_du_reseau"], ["L2W"])
        self.assertEqual(r["bases_autre_code_l2"], [])
        # Version fine : une base sur un autre code que le réseau.
        b3 = copy.deepcopy(b2)
        b3["l2_stations"] = {"EXL2": "C"}
        r3 = coeur.resumer([{"jour": "j", "session": "s02", "bilan": b3}])
        self.assertEqual(r3["bases_autre_code_l2"], ["EXL2 L2C"])
        self.assertIn("Code GPS L2 du réseau : L2W. Bases sur un autre code, celui qu'elles suivent sur le plus "
                      "de satellites : EXL2 L2C.", coeur.resultat_md({
                          "commit": "abc", "reglages": {"session_h": 2, "max_km": 150, "elev": 10, "systemes": "G,E"},
                          "passages": [1], "ecartees": [], "erreurs": [], "resume": r3}))
        # Sans code commun, et bilan d'avant la règle (clé absente : rien n'est écrit).
        b2["l2_plan"] = None
        r = coeur.resumer([{"jour": "j", "session": "s01", "bilan": b2}])
        self.assertEqual(r["code_l2_du_reseau"], ["aucun commun"])
        self.assertEqual(coeur.resumer([{"jour": "j", "session": "s00", "bilan": b1}])["code_l2_du_reseau"], [])


if __name__ == "__main__":
    unittest.main()
