"""Essais de scripts/veille-outils.py (sans réseau : la lecture des dépôts est simulée).

  python3 -m unittest discover -s scripts -p "test_veille_outils.py"
"""
import importlib.util
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location("veille", Path(__file__).with_name("veille-outils.py"))
veille = importlib.util.module_from_spec(spec)
spec.loader.exec_module(veille)

TAGS = "\n".join([
    "1111111111111111111111111111111111111111\trefs/tags/v0.7.9",
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\trefs/tags/v0.7.17",
    "f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c\trefs/tags/v0.7.17^{}",
    "2222222222222222222222222222222222222222\trefs/tags/v0.8.0-rc1",
    "3333333333333333333333333333333333333333\trefs/tags/notes",
])
HEAD = "081071364d6a9316c9919f8f0cae96cf8ee5a2e7\tHEAD\n"


def faux(sorties):
    def lire(depot, args):
        if depot == "injoignable":
            raise RuntimeError("fatal: dépôt introuvable")
        return sorties["--tags" if "--tags" in args else "HEAD"]
    return lire


class Versions(unittest.TestCase):
    def test_derniere_etiquette_naturelle_sans_preversion(self):
        # v0.7.17 > v0.7.9 (tri naturel), rc ignorée, étiquette annotée : commit déréférencé.
        self.assertEqual(veille.derniere_etiquette(TAGS),
                         ("v0.7.17", "f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c"))

    def test_tete(self):
        self.assertEqual(veille.tete(HEAD), "081071364d6a9316c9919f8f0cae96cf8ee5a2e7")

    def test_meme_version(self):
        c = "f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c"
        self.assertTrue(veille.meme_version(c, "v0.7.17", c, "commit"))
        self.assertTrue(veille.meme_version("f4d5a02c2e", None, c, "commit"))
        self.assertFalse(veille.meme_version("9a1506679f", None, c, "commit"))
        self.assertFalse(veille.meme_version("f4d5", None, c, "commit"))  # trop court
        self.assertTrue(veille.meme_version("8.30.1", "v8.30.1", None, "etiquette"))
        self.assertFalse(veille.meme_version("v4.1.4", "v4.2.0", None, "etiquette"))


class Examen(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.racine = Path(self.dir.name)
        (self.racine / "Dockerfile").write_text(
            "ARG MRTKLIB_COMMIT=9a1506679f698e5e4dfc75486d94a3983fcb20ea\n"
            "ARG VBS_COMMIT=081071364d6a9316c9919f8f0cae96cf8ee5a2e7\n")
        self.lire = faux({"--tags": TAGS, "HEAD": HEAD})

    def tearDown(self):
        self.dir.cleanup()

    def outil(self, **k):
        o = {"nom": "x", "depot": "d", "suivi": "tag", "fichier": "Dockerfile",
             "motif": r"ARG MRTKLIB_COMMIT=([0-9a-f]{40})", "forme": "commit"}
        o.update(k)
        return o

    def test_nouvelle_version_detectee(self):
        r = veille.examiner(self.outil(), self.racine, self.lire)
        self.assertTrue(r["nouveau"])
        self.assertEqual(r["derniere"], "v0.7.17 (f4d5a02c2e)")

    def test_a_jour_par_head(self):
        r = veille.examiner(self.outil(suivi="head", motif=r"ARG VBS_COMMIT=([0-9a-f]{40})"),
                            self.racine, self.lire)
        self.assertFalse(r["nouveau"])
        self.assertIsNone(r["erreur"])

    def test_outil_de_reference_connu(self):
        o = {"nom": "ref", "depot": "d", "suivi": "tag", "connu": "v0.7.17"}
        self.assertFalse(veille.examiner(o, self.racine, self.lire)["nouveau"])
        o["connu"] = "v0.7.9"
        self.assertTrue(veille.examiner(o, self.racine, self.lire)["nouveau"])

    def test_depot_injoignable_signale_sans_alerte(self):
        r = veille.examiner(self.outil(depot="injoignable"), self.racine, self.lire)
        self.assertFalse(r["nouveau"])
        self.assertIn("injoignable", r["erreur"])

    def test_motif_absent(self):
        r = veille.examiner(self.outil(motif=r"ARG ABSENT=(\w+)"), self.racine, self.lire)
        self.assertIn("motif introuvable", r["erreur"])

    def test_rapport_et_signature(self):
        r = veille.examiner(self.outil(), self.racine, self.lire)
        texte = veille.rapport([r])
        self.assertIn("1 nouvelle(s) version(s)", texte)
        self.assertIn("<!-- veille-outils: x=v0.7.17 (f4d5a02c2e) -->", texte)
        self.assertIn("Rien de nouveau", veille.rapport([]))


class Configuration(unittest.TestCase):
    def test_configuration_du_depot_lisible_et_motifs_trouves(self):
        racine = Path(__file__).resolve().parent.parent
        import tomllib
        outils = tomllib.loads((racine / "scripts/veille-outils.toml").read_text())["outil"]
        self.assertGreaterEqual(len(outils), 5)
        for o in outils:
            if o.get("fichier"):
                self.assertIsNotNone(veille.version_utilisee(o, racine), o["nom"])


if __name__ == "__main__":
    unittest.main()
