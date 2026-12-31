"""Essais de scripts/veille-outils.py et veille-outils-issue.py (sans réseau : tout est simulé).

  python3 -m unittest discover -s scripts -p "test_veille_outils.py"
"""
import contextlib
import email.message
import importlib.util
import io
import json
import re
import tempfile
import tomllib
import unittest
import urllib.error
from pathlib import Path

RACINE = Path(__file__).resolve().parent.parent


def charger(nom, fichier):
    spec = importlib.util.spec_from_file_location(nom, Path(__file__).with_name(fichier))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


veille = charger("veille", "veille-outils.py")
veille.PAUSE_S = 0
issue = charger("issue", "veille-outils-issue.py")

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
        self.assertNotIn("Un hub installé ne la reçoit", texte)


    def test_fichier_absent_est_une_erreur_de_configuration(self):
        r = veille.examiner(self.outil(fichier="Absent"), self.racine, self.lire)
        self.assertTrue(r["configuration"])
        self.assertIn("fichier illisible : Absent", r["erreur"])
        self.assertTrue(veille.examiner(self.outil(motif="ARG ABSENT=(x)"), self.racine, self.lire)["configuration"])
        self.assertTrue(veille.examiner(self.outil(suivi="autre"), self.racine, self.lire)["configuration"])
        self.assertTrue(veille.examiner(self.outil(etiquette="rien-(1)"), self.racine, self.lire)["configuration"])
        sans = {"nom": "x", "depot": "d", "suivi": "tag"}
        self.assertTrue(veille.examiner(sans, self.racine, self.lire)["configuration"])
        # Injoignable : simple avertissement.
        self.assertFalse(veille.examiner(self.outil(depot="injoignable"), self.racine, self.lire)["configuration"])

    def test_panne_passagere_reessayee(self):
        appels = []

        def lire(depot, args):
            appels.append(depot)
            if len(appels) < 3:
                raise RuntimeError("panne")
            return TAGS
        self.assertIsNone(veille.examiner(self.outil(), self.racine, lire)["erreur"])
        self.assertEqual(len(appels), 3)

    def test_nom_d_etiquette_hostile_ignore(self):
        sha = "4" * 40
        tags = TAGS + "".join(f"\n{sha}\trefs/tags/{n}" for n in ("v9@quelqu-un", "v9-->", "v9|x", "v9`x`"))
        self.assertEqual(veille.derniere_etiquette(tags)[0], "v0.7.17")

    def test_erreur_du_depot_sans_mention(self):
        def lire(depot, args):
            raise RuntimeError("remote: demander à @quelqu-un <!-- x --> | #1")
        self.assertNotRegex(veille.examiner(self.outil(), self.racine, lire)["erreur"], r"[@<>|#]")

    def test_majeure(self):
        tags = "\n".join(f"{str(i) * 40}\trefs/tags/{n}" for i, n in enumerate(
            ("REL_18_9", "REL_19_1", "REL_19_2", "REL_19_10", "REL_20_BETA1", "REL_20_0", "autre9"), 1))
        (self.racine / "compose").write_text("    image: ${X:-base:19}\n# base:17\n    image: base:19\n")
        o = {"nom": "base", "depot": "d", "suivi": "majeure", "etiquette": r"REL_(\d+_\d+)",
             "fichier": "compose", "motif": r"image: (?:\$\{X:-)?base:(\d+)", "connu": "19.10"}
        lire = faux({"--tags": tags})
        r = veille.examiner(o, self.racine, lire)
        self.assertIsNone(r["erreur"])
        self.assertFalse(r["nouveau"])          # à jour dans sa majeure
        self.assertEqual(r["majeure"], "20.0")  # la bêta ne compte pas ; dite à part
        texte = veille.rapport([r])
        self.assertIn("### Version majeure plus récente", texte)
        self.assertIn("<!-- veille-outils: base, majeure=20.0 -->", texte)
        r = veille.examiner({**o, "connu": "19.2"}, self.racine, lire)
        self.assertTrue(r["nouveau"])
        self.assertTrue(r["derniere"].startswith("19.10 "))
        # Majeure changée dans le dépôt sans changer « connu » : à corriger.
        self.assertTrue(veille.examiner({**o, "connu": "18.9"}, self.racine, lire)["configuration"])

    def test_version_complete_relevee_dans_compose(self):
        tags = "a" * 40 + "\trefs/tags/REL_19_1"
        o = next(x for x in tomllib.loads((RACINE / "scripts/veille-outils.toml").read_text())["outil"]
                 if x["nom"] == "PostgreSQL")
        (self.racine / "docker-compose.yml").write_text("image: postgres:19.1@sha256:" + "a" * 64)
        r = veille.examiner({**o, "connu": "19.0"}, self.racine, faux({"--tags": tags}))
        self.assertIsNone(r["erreur"])
        self.assertEqual(r["utilisee"], "19.1")
        self.assertFalse(r["nouveau"])

    def test_branche_stable(self):
        tags = "\n".join(f"{'5' * 40}\trefs/tags/release-{n}" for n in ("1.30.9", "1.31.11", "1.4.7"))
        (self.racine / "F").write_text("FROM nginx:1.30-alpine@x\n")
        o = self.outil(fichier="F", motif=r"nginx:(\d+\.\d+)", forme="etiquette",
                       etiquette=r"release-(\d+\.\d*[02468])\.\d+")
        self.assertFalse(veille.examiner(o, self.racine, faux({"--tags": tags}))["nouveau"])
        tags += f"\n{'6' * 40}\trefs/tags/release-1.32.0"
        self.assertTrue(veille.examiner(o, self.racine, faux({"--tags": tags}))["nouveau"])

    def test_image_ecrite_a_plusieurs_endroits(self):
        a, b = "sha256:" + "a" * 64, "sha256:" + "b" * 64
        (self.racine / "A").write_text(f"FROM d:1@{a}\nFROM d:1@{a}\n")
        (self.racine / "B").write_text(f"ARG D=d:1@{a}\n")
        o = {"nom": "d", "depot": "d:1", "suivi": "image", "fichiers": ["A", "B"],
             "motif": r"d:1@(sha256:[0-9a-f]{64})"}
        self.assertFalse(veille.examiner(o, self.racine, self.lire, lambda i: a)["nouveau"])
        self.assertTrue(veille.examiner(o, self.racine, self.lire, lambda i: b)["nouveau"])
        (self.racine / "B").write_text(f"ARG D=d:1@{b}\n")   # un seul des deux est en retard
        self.assertTrue(veille.examiner(o, self.racine, self.lire, lambda i: b)["nouveau"])


class Registre(unittest.TestCase):
    def test_decouper_image(self):
        self.assertEqual(veille.decouper_image("debian:trixie-slim"),
                         ("registry-1.docker.io", "library/debian", "trixie-slim"))
        self.assertEqual(veille.decouper_image("certbot/certbot:v5"),
                         ("registry-1.docker.io", "certbot/certbot", "v5"))
        self.assertEqual(veille.decouper_image("ghcr.io/o/m:1.2"), ("ghcr.io", "o/m", "1.2"))
        with self.assertRaises(veille.Configuration):
            veille.decouper_image("debian")

    def registre(self, realm, empreinte="sha256:" + "c" * 64):
        """Faux registre : 401 sans jeton, jeton anonyme, puis l'empreinte."""
        vus = []

        class Reponse(io.BytesIO):
            headers = {"Docker-Content-Digest": empreinte}

        def ouvrir(demande, timeout):
            if isinstance(demande, str):
                vus.append(demande)
                return Reponse(json.dumps({"token": "jeton-factice"}).encode())
            vus.append((demande.method, demande.full_url, demande.get_header("Authorization")))
            if not demande.has_header("Authorization"):
                h = email.message.Message()
                h["WWW-Authenticate"] = f'Bearer realm="{realm}",service="s"'
                raise urllib.error.HTTPError(demande.full_url, 401, "non", h, io.BytesIO())
            return Reponse(b"")
        return ouvrir, vus

    def test_empreinte_lue_sans_compte(self):
        ouvrir, vus = self.registre("https://jeton.invalid/t")
        self.assertEqual(veille.lire_registre("debian:trixie-slim", ouvrir), "sha256:" + "c" * 64)
        url = "https://registry-1.docker.io/v2/library/debian/manifests/trixie-slim"
        self.assertEqual(vus, [("HEAD", url, None),
                               "https://jeton.invalid/t?service=s&scope=repository%3Alibrary%2Fdebian%3Apull",
                               ("HEAD", url, "Bearer jeton-factice")])

    def test_reponses_refusees(self):
        with self.assertRaises(urllib.error.HTTPError):
            veille.lire_registre("d:1", self.registre("http://jeton.invalid/t")[0])
        with self.assertRaises(RuntimeError):
            veille.lire_registre("d:1", self.registre("https://jeton.invalid/t", "abc")[0])


class Issue(unittest.TestCase):
    """Une seule issue, sans répétition (« gh » simulé)."""

    def setUp(self):
        self.issues, self.commentaires = [], []

    def gh(self, *a, entree=None):
        if a[:2] == ("issue", "list"):
            self.assertIn("github-actions", a)
            return json.dumps(self.issues)
        if a[:2] == ("issue", "create"):
            self.issues.append({"number": 7, "title": a[3], "state": "OPEN", "body": entree})
        elif a[:2] == ("issue", "edit"):
            self.issues[-1]["body"] = entree
        elif a[:2] == ("issue", "reopen"):
            self.issues[-1]["state"] = "OPEN"
        elif a[:2] == ("issue", "comment"):
            self.commentaires.append(entree)
        else:
            self.fail(a)
        return ""

    @staticmethod
    def rapport(*nouveaux, panne=False):
        base = {"role": "r", "utilisee": "1", "majeure": None, "configuration": False}
        r = [{**base, "nom": n, "derniere": v, "nouveau": True, "erreur": None} for n, v in nouveaux]
        if panne:
            r.append({**base, "nom": "p", "derniere": None, "nouveau": False, "erreur": "dépôt injoignable"})
        return veille.rapport(r)

    def publier(self, *nouveaux, panne=False):
        return issue.publier(self.rapport(*nouveaux, panne=panne), self.gh)

    def test_vie_de_l_issue(self):
        self.publier()
        self.assertEqual(self.issues, [])                    # rien à signaler : pas d'issue
        self.publier(("a", "2"))
        self.publier(("a", "2"))
        self.assertEqual((len(self.issues), self.commentaires), (1, []))
        self.publier(("a", "2"), ("b", "5"))                 # seule la nouveauté est commentée
        self.assertEqual(len(self.commentaires), 1)
        self.assertIn("- b=5", self.commentaires[0])
        self.assertNotIn("- a=2", self.commentaires[0])
        self.publier(("a", "2"), panne=True)                 # b injoignable : rien n'est oublié
        self.publier(("a", "2"), ("b", "5"))
        self.assertEqual(len(self.commentaires), 1)
        self.publier(("b", "5"))                             # a adoptée : description à jour, sans bruit
        self.assertEqual(issue.signales(self.issues[0]["body"]), {"b=5"})
        self.assertEqual(len(self.commentaires), 1)

    def test_panne_avec_et_sans_nouveaute(self):
        self.publier(("a", "2"), ("b", "5"))
        self.publier(("a", "2"), ("c", "1"), panne=True)
        self.publier(("a", "2"), ("b", "5"), ("c", "1"))
        self.assertEqual(len(self.commentaires), 1)
        self.assertIn("- c=1", self.commentaires[0])
        self.assertNotIn("- b=5", self.commentaires[0])

    def test_panne_visible_sans_commentaire(self):
        self.publier(("a", "2"))
        self.publier(panne=True)
        self.assertIn("dépôt injoignable", self.issues[0]["body"])
        self.assertEqual(issue.signales(self.issues[0]["body"]), {"a=2"})
        self.publier(("a", "2"))
        self.assertNotIn(issue.INCOMPLET, self.issues[0]["body"])
        self.assertEqual(self.commentaires, [])

    def test_issue_fermee(self):
        self.publier(("a", "2"))
        self.issues[0]["state"] = "CLOSED"
        self.publier(("a", "2"))
        self.assertEqual((len(self.issues), self.issues[0]["state"]), (1, "CLOSED"))
        self.publier(("a", "3"))
        self.assertEqual((len(self.issues), self.issues[0]["state"]), (1, "OPEN"))

    def test_titre_voisin_ignore(self):
        self.issues.append({"number": 1, "title": "Veille des outils : une idée", "state": "OPEN", "body": "x"})
        self.publier(("a", "2"))
        self.assertEqual([i["body"] for i in self.issues][0], "x")
        self.assertEqual(len(self.issues), 2)


class Configuration(unittest.TestCase):
    def test_configuration_du_depot_lisible_et_motifs_trouves(self):
        racine = Path(__file__).resolve().parent.parent
        import tomllib
        outils = tomllib.loads((racine / "scripts/veille-outils.toml").read_text())["outil"]
        self.assertGreaterEqual(len(outils), 5)
        for o in outils:
            if veille.fichiers(o):
                self.assertIsNotNone(veille.version_utilisee(o, racine), o["nom"])

    def test_second_fichier_manquant(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "present").write_text("v1")
            o = {"nom": "x", "fichiers": ["present", "absent"], "motif": "(v1)"}
            with self.assertRaisesRegex(veille.Configuration, "fichier illisible : absent"):
                veille.version_utilisee(o, Path(d))

    def test_erreur_de_configuration_fait_echouer_la_veille(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "liste.toml").write_text('[[outil]]\nnom = "x"\ndepot = "d"\nsuivi = "tag"\n'
                                                'fichier = "Absent"\nmotif = "(x)"\n')
            sortie, erreur = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(sortie), contextlib.redirect_stderr(erreur):
                rc = veille.main(["--racine", d, "--config", "liste.toml"])
        self.assertEqual(rc, 1)
        self.assertIn("Absent", erreur.getvalue())
        self.assertIn("**à corriger**", sortie.getvalue())

    @staticmethod
    def suit(outils, fichier, ligne):
        return any(fichier in veille.fichiers(o) and re.search(o["motif"], ligne) for o in outils)

    def test_chaque_image_exterieure_est_suivie(self):
        """Une image ajoutée à docker-compose.yml, à deploy/ ou à tiers/ sans entrée dans la liste est refusée."""
        outils = tomllib.loads((RACINE / "scripts/veille-outils.toml").read_text())["outil"]
        images = [l for l in (RACINE / "docker-compose.yml").read_text().splitlines()
                  if re.match(r"\s+image:", l) and "rtkc-hub/" not in l]
        self.assertGreaterEqual(len(images), 6)
        for l in images:
            self.assertTrue(self.suit(outils, "docker-compose.yml", l), l)
        fonds = [(p.relative_to(RACINE).as_posix(), l)
                 for p in sorted([*(RACINE / "deploy").rglob("*Dockerfile"), *(RACINE / "tiers").glob("*/Dockerfile")])
                 for l in p.read_text().splitlines()
                 if not l.startswith("#") and re.search(r"@sha256:[0-9a-f]{64}", l)]
        self.assertGreaterEqual(len(fonds), 6)
        banc = "scripts/capacite/hub-rust.Dockerfile"
        fonds.extend((banc, ligne) for ligne in (RACINE / banc).read_text().splitlines() if ligne.startswith("FROM "))
        for f, l in fonds:
            par_empreinte = [o for o in outils if o["suivi"] == "image"]
            self.assertTrue(self.suit(par_empreinte, f, l), f"{f} : {l}")
        self.assertFalse(self.suit(outils, "docker-compose.yml", "    image: inconnue:1"))


if __name__ == "__main__":
    unittest.main()
