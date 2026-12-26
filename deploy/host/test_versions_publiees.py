# SPDX-License-Identifier: AGPL-3.0-or-later
"""Versions publiées du hub : fichier du dépôt, lecture tolérante, état d'après de vrais dépôts git
jetables (aucun réseau)."""
import json
import os
import pathlib
import runpy
import subprocess
import tempfile
import unittest

ICI = pathlib.Path(__file__).resolve().parent
V = runpy.run_path(str(ICI / "versions_publiees.py"))
strict, tolerant, releve, installable, derniere, rang = (V[k] for k in (
    "lire_strict", "lire_tolerant", "releve", "installable", "derniere", "rang"))
Illisible = V["Illisible"]
T = "2027-01-10T09:00:00Z"
APRES = "2027-01-11T09:00:00Z"


def entree(etiquette="v1.0.1", **k):
    e = {"version": etiquette[1:], "etiquette": etiquette, "publiee_le": T, "gravite": "normale",
         "resume": {"fr": "Corrige la carte.", "en": "Fixes the map."},
         "etalement": [[0, 10], [3, 50], [7, 100]], "suspendue": False}
    e.update(k)
    return {c: v for c, v in e.items() if v is not ...}


def doc(*entrees, **k):
    return json.dumps({"format": 1, "versions": list(entrees), **k}).encode()


class Fichier(unittest.TestCase):
    def test_fichier_du_depot(self):
        self.assertEqual(strict((ICI.parent / "versions-publiees.json").read_bytes()), [])

    def test_strict_accepte_une_liste_bien_formee(self):
        self.assertEqual(strict(doc(entree(), entree("v1.1.0-rc.2", gravite="securite", suspendue=True),
                                    entree("v1.1.0", gravite="defaut-grave", etalement=[[0, 100]],
                                           resume={"fr": "Deux mots\u00a0: fini.", "en": "Done."}))), [])

    def test_strict_refuse_chaque_faute(self):
        fautes = {
            "étiquette sans v": entree(etiquette="1.0.1"), "zéro devant": entree("v1.01.0"), "bêta": entree("v1.0.1-beta"),
            "chiffre non ASCII": entree("v1.0.\u0661"), "saut de ligne": entree("v1.0.1\n"), "version différente": entree(version="1.0.2"),
            "gravité inconnue": entree(gravite="critique"), "gravité absente": entree(gravite=...),
            "date sans Z": entree(publiee_le="2027-01-10T09:00:00"), "date impossible": entree(publiee_le="2027-02-30T09:00:00Z"),
            "résumé d'une langue": entree(resume={"fr": "a"}), "résumé vide": entree(resume={"fr": "", "en": "a"}),
            "résumé long": entree(resume={"fr": "a" * 301, "en": "a"}), "deux lignes": entree(resume={"fr": "a\nb", "en": "a"}),
            "sens d'écriture": entree(resume={"fr": "a\u202eb", "en": "a"}),
            "étalement sans 100": entree(etalement=[[0, 10], [3, 50]]), "jours décroissants": entree(etalement=[[3, 10], [0, 100]]),
            "pourcentage décroissant": entree(etalement=[[0, 50], [3, 10], [7, 100]]), "jour vrai/faux": entree(etalement=[[False, 100]]),
            "étalement vide": entree(etalement=[]), "suspendue en texte": entree(suspendue="false"), "suspendue absente": entree(suspendue=...),
            "clé inconnue": entree(suspendu=True), "pas un objet": "v1.0.1",
        }
        for nom, e in fautes.items():
            with self.subTest(nom):
                self.assertNotEqual(strict(doc(e)), [])
        self.assertNotEqual(strict(doc(entree(), entree())), [], "étiquette en double")
        double = doc(entree()).replace(b'"suspendue": false', b'"suspendue": true, "suspendue": false')
        self.assertNotEqual(strict(double), [], "clé en double")
        for brut in (b"", b"[]", b"{", b'{"format": 2, "versions": []}', b'{"format": true, "versions": []}', b'{"format": 1}',
                     b"\xff\xfe", b"[" * 60000, doc() + b" " * 70000, doc(autre=1)):
            self.assertNotEqual(strict(brut), [], brut[:30])

    def test_tolerant_ignore_et_compte(self):
        ok, ignorees = tolerant(doc(entree("v1.0.2"), "x", entree("v1.0.10"), entree("v1.0.1", publiee_le="hier"),
                                    entree("v1.0.3"), entree("v1.0.3"), entree("--force"), entree("v1.1.0-rc.2"),
                                    entree("v1.1.0-rc.10"), entree("v1.1.0", version="9")))
        self.assertEqual([e["tag"] for e in ok], ["v1.1.0-rc.10", "v1.1.0-rc.2", "v1.0.10", "v1.0.2"])
        self.assertEqual(ignorees, 6)

    def test_tolerant_ne_devine_ni_gravite_ni_suspension(self):
        for g in ("critique", "SECURITE", ["securite"], None, ...):
            self.assertEqual(tolerant(doc(entree(gravite=g)))[0][0]["severity"], "normale", repr(g))
        self.assertEqual(tolerant(doc(entree(gravite="securite")))[0][0]["severity"], "securite")
        for s, attendu in ((False, False), (..., False), (True, True), ("false", True), (0, True), (None, True)):
            self.assertIs(tolerant(doc(entree(suspendue=s)))[0][0]["suspended"], attendu, repr(s))
        self.assertEqual(tolerant(doc(entree(etalement=[[0, 200]])))[0][0]["rollout"], [[0, 10], [3, 50], [7, 100]])
        self.assertEqual(tolerant(doc(entree(etalement=[[2, 100]])))[0][0]["rollout"], [[2, 100]])

    def test_tolerant_nettoie_le_resume(self):
        e = tolerant(doc(entree(resume={"fr": "a\n<b>\x1b[31m\u202e\ud800é", "en": 3})))[0][0]
        self.assertEqual(e["fr"], "a <b>[31mé")
        self.assertEqual(e["en"], e["fr"])
        self.assertEqual(len(tolerant(doc(entree(resume={"en": "x" * 999})))[0][0]["fr"]), 300)
        self.assertIsNone(tolerant(doc(entree(resume=...)))[0][0]["fr"])
        for brut in (b"[" * 60000, b"{}", doc() + b" " * 70000, b'{"format": 1, "versions": {}}'):
            with self.assertRaises(Illisible):
                tolerant(brut)

    def test_tolerant_compte_ce_qui_depasse_deux_cents(self):
        ok, ignorees = tolerant(doc(*(entree("v1.0.%d" % i) for i in range(203))))
        self.assertEqual((len(ok), ignorees), (200, 3))

    def test_ordre_des_versions(self):
        tri = ["v0.9.9", "v1.0.0-rc.2", "v1.0.0-rc.10", "v1.0.0", "v1.0.2", "v1.0.10", "v1.1.0"]
        self.assertEqual(sorted(reversed(tri), key=rang), tri)


class Git(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.t = pathlib.Path(t.name)
        env = {"HOME": t.name, "GIT_CONFIG_NOSYSTEM": "1", **{"GIT_%s_%s" % (a, b): v for a in ("AUTHOR", "COMMITTER")
               for b, v in (("NAME", "essai"), ("EMAIL", "essai@example.invalid"))}}
        ancien = dict(os.environ)
        os.environ.update(env)
        self.addCleanup(lambda: (os.environ.clear(), os.environ.update(ancien)))
        self.git(None, "init", "-q", "--bare", "-b", "main", self.t / "origine")
        self.git(None, "clone", "-q", self.t / "origine", self.t / "dev")
        self.git("dev", "checkout", "-q", "-B", "main")
        self.a = self.publier("v1.0.0")
        self.hub = self.cloner("hub")

    def git(self, ou, *args):
        cmd = ["git"] + ([] if ou is None else ["-C", str(self.t / ou)]) + [str(a) for a in args]
        return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout.strip()

    def cloner(self, nom, *options):
        self.git(None, "clone", "-q", *options, "file://%s" % (self.t / "origine"), self.t / nom)
        return self.t / nom

    def avancer(self, *entrees, brut=None):
        """Un commit de main, avec la liste des versions."""
        f = self.t / "dev/deploy/versions-publiees.json"
        f.parent.mkdir(exist_ok=True)
        f.write_bytes(brut if brut is not None else doc(*entrees))
        self.git("dev", "add", "-A")
        self.git("dev", "commit", "-q", "--allow-empty", "-m", "suite")
        self.git("dev", "push", "-q", "origin", "main")
        return self.git("dev", "rev-parse", "HEAD")

    def publier(self, etiquette):
        c = self.avancer()
        self.git("dev", "tag", etiquette)
        self.git("dev", "push", "-q", "origin", etiquette)
        return c

    def relever(self, ou="hub", debut=APRES):
        """La récupération et la lecture de l'hôte (depot_recuperer), rangées comme il le fait."""
        p = subprocess.run(["bash", "-c", '. "$1"; depot_recuperer "$2"', "x", str(ICI.parent / "git-depot.sh"),
                            str(self.t / ou)], capture_output=True, check=False)
        r = releve(str(self.t / ou), debut, p.returncode == 0)
        d = self.t / ou / "data/host"
        d.mkdir(parents=True, exist_ok=True)
        (d / "updates.json").write_text(json.dumps({"hub_releases": r}))
        return r

    def etats(self, r):
        return {e["tag"]: e["state"] for e in r["items"]}

    def test_liste_vide_et_fichier_absent(self):
        r = self.relever()
        self.assertEqual((r["ok"], r["items"], r["checked_at"], r["installed_tag"]), (True, [], APRES, "v1.0.0"))
        self.git("dev", "rm", "-q", "deploy/versions-publiees.json")
        self.git("dev", "commit", "-q", "-m", "retrait")
        self.git("dev", "push", "-q", "origin", "main")
        r = self.relever(debut="2027-01-12T09:00:00Z")
        self.assertEqual((r["ok"], r["checked_at"]), (False, APRES), "fichier absent : pas une lecture réussie")

    def test_etats_et_hub_plus_recent(self):
        self.publier("v1.0.1")
        self.avancer(entree("v1.0.0"), entree("v1.0.1"))
        r = self.relever()
        self.assertEqual(self.etats(r), {"v1.0.0": "installee", "v1.0.1": "disponible"})
        # Hub qui suit main, au-delà de la version : installée, jamais proposée.
        self.git("hub", "merge", "-q", "--ff-only", "origin/main")
        r = self.relever()
        self.assertEqual(self.etats(r), {"v1.0.1": "installee"})
        self.assertIsNone(r["installed_tag"])
        self.assertEqual(installable(self.hub, "v1.0.1"), (None, None))
        # Modifications locales : ni l'un ni l'autre.
        autre = self.cloner("autre")
        self.git("autre", "reset", "-q", "--hard", self.a)
        self.git("autre", "commit", "-q", "--allow-empty", "-m", "local")
        self.assertEqual(self.etats(self.relever("autre"))["v1.0.1"], "divergente")
        self.assertIn("modifications", installable(autre, "v1.0.1")[1])

    def test_etiquette_doit_exister_dans_le_depot_distant_et_dans_main(self):
        self.publier("v1.0.1")
        self.git("dev", "checkout", "-q", "-b", "ailleurs")
        self.git("dev", "commit", "-q", "--allow-empty", "-m", "hors de main")
        self.git("dev", "tag", "v1.0.2")
        self.git("dev", "push", "-q", "origin", "v1.0.2")
        self.git("dev", "checkout", "-q", "main")
        self.git("hub", "tag", "v1.0.3")
        self.avancer(entree("v1.0.1"), entree("v1.0.2"), entree("v1.0.3"), entree("v1.0.4"))
        r = self.relever()
        self.assertEqual((list(self.etats(r)), r["ignored"]), (["v1.0.1"], 3))
        for v, mot in (("v1.0.2", "branche main"), ("v1.0.3", "n'existe pas"), ("v1.0.4", "n'existe pas"), ("--force", "forme")):
            self.assertIn(mot, installable(self.hub, v)[1])
        self.assertIsNotNone(installable(self.hub, "v1.0.1")[0])
        # Étiquette supprimée du dépôt distant : elle disparaît d'ici, l'étiquette locale de l'exploitant reste.
        self.git("dev", "push", "-q", "origin", ":refs/tags/v1.0.1")
        self.assertEqual(self.relever()["items"], [])
        self.assertIn("v1.0.3", self.git("hub", "tag"))

    def test_suspendue_ou_hors_liste_non_installable(self):
        self.publier("v1.0.1")
        self.publier("v1.0.2")
        self.avancer(entree("v1.0.1", suspendue=True))
        r = self.relever()
        self.assertTrue(r["items"][0]["suspended"])
        self.assertIn("suspendue", installable(self.hub, "v1.0.1")[1])
        self.assertIn("pas dans la liste", installable(self.hub, "v1.0.2")[1])

    def test_depot_injoignable_garde_la_date_de_la_derniere_reussite(self):
        self.publier("v1.0.1")
        self.avancer(entree("v1.0.1"))
        self.relever()
        (self.t / "origine").rename(self.t / "parti")
        r = self.relever(debut="2027-01-13T09:00:00Z")
        self.assertEqual((r["ok"], r["checked_at"], r["tried_at"]), (False, APRES, "2027-01-13T09:00:00Z"))
        self.assertEqual(self.etats(r), {"v1.0.1": "disponible"}, "la dernière liste connue reste transmise")
        f = self.hub / "data/host/updates.json"
        for faux in ("2099-01-01T00:00:00Z", "hier", 3, None):
            f.write_text(json.dumps({"hub_releases": {"checked_at": faux}}))
            self.assertIsNone(self.relever(debut="2027-01-13T09:00:00Z")["checked_at"], repr(faux))

    def test_fichier_illisible_n_est_pas_une_lecture_reussie(self):
        self.avancer(brut=b"{")
        self.assertFalse(self.relever()["ok"])
        self.avancer(brut=doc() + b" " * 70000)
        self.assertFalse(self.relever()["ok"])

    def test_mise_a_jour_inachevee(self):
        b = self.publier("v1.0.1")
        self.avancer(entree("v1.0.1"))
        self.relever()
        self.git("hub", "merge", "-q", "--ff-only", b)
        self.git("hub", "update-ref", "refs/rtkc/maj-avant", self.a)
        r = self.relever()
        self.assertEqual((self.etats(r), r["unfinished"], r["installed_tag"]), ({"v1.0.1": "disponible"}, True, "v1.0.0"))
        self.assertEqual(installable(self.hub, "v1.0.1"), (b, None), "à refaire, pas déjà installée")
        # Le code récupéré est déjà plus loin que la version : l'installer serait un recul.
        self.git("hub", "merge", "-q", "--ff-only", "origin/main")
        self.assertEqual(self.etats(self.relever()), {"v1.0.1": "inconnue"})
        self.assertIn("inachevée", installable(self.hub, "v1.0.1")[1])

    def test_clones_particuliers(self):
        self.publier("v1.0.1")
        self.avancer(entree("v1.0.0"), entree("v1.0.1"))
        self.cloner("fixe", "--branch", "v1.0.0")
        self.assertEqual(self.etats(self.relever("fixe")), {"v1.0.0": "installee", "v1.0.1": "disponible"})
        self.cloner("seule", "--single-branch", "--branch", "main")
        self.assertEqual(self.etats(self.relever("seule")), {"v1.0.1": "installee"})
        self.cloner("court", "--depth", "1")
        self.git("court", "commit", "-q", "--allow-empty", "-m", "local")
        self.publier("v1.0.2")
        self.avancer(entree("v1.0.2"))
        self.assertEqual(self.etats(self.relever("court")), {"v1.0.2": "inconnue"},
                         "historique partiel : on ne sait pas, on ne l'affirme pas")
        (self.t / "archive").mkdir()
        r = self.relever("archive")
        self.assertEqual((r["ok"], r["checked_at"], r["items"]), (False, None, []), "installé depuis l'archive, sans git")

    def etiqueter(self, *noms):
        for n in noms:
            self.git("dev", "tag", n)
        self.git("dev", "push", "-q", "--tags", "origin")

    def test_toutes_les_versions_manquantes_sont_transmises(self):
        # Une correction de sécurité ne disparaît ni derrière des candidates, ni derrière des versions ordinaires.
        self.avancer()
        rc, suite = ["v1.1.0-rc.%d" % i for i in range(1, 21)], ["v1.0.%d" % i for i in range(2, 25)]
        self.etiqueter("v1.0.1", *rc, *suite)
        self.avancer(entree("v1.0.1", gravite="securite"), *map(entree, rc + suite))
        r = self.relever()
        self.assertEqual((len(r["items"]), r["ignored"]), (44, 0))
        self.assertEqual((r["items"][-1]["tag"], r["items"][-1]["severity"]), ("v1.0.1", "securite"))

    def test_versions_deja_contenues_reduites_a_celles_qui_servent(self):
        self.etiqueter("v0.1.0", "v0.2.0-rc.1", "v0.2.0-rc.2", "v0.2.0", "v0.3.0", "v0.4.0", "v0.5.0")
        self.publier("v2.0.0")
        self.avancer(*map(entree, ("v0.1.0", "v0.2.0-rc.1", "v0.2.0-rc.2", "v0.2.0", "v2.0.0")),
                     *(entree(v, suspendue=True) for v in ("v0.3.0", "v0.4.0")), entree("v1.0.0"))
        self.assertEqual(self.etats(self.relever()), {"v2.0.0": "disponible", "v1.0.0": "installee", "v0.4.0": "installee",
                                                      "v0.2.0-rc.2": "installee"})

    def test_numero_plus_bas_etiquete_plus_tard_n_est_pas_une_mise_a_jour(self):
        self.publier("v1.1.0")
        self.git("hub", "pull", "-q", "origin", "main")
        self.publier("v1.0.5")
        haute = self.publier("v1.1.1")
        self.avancer(entree("v1.1.0"), entree("v1.0.5"), entree("v1.1.1"))
        self.assertEqual(self.etats(self.relever())["v1.1.0"], "installee")
        self.assertEqual(installable(self.hub, "v1.0.5"), (None, None))
        self.assertEqual(installable(self.hub, "v1.1.1"), (haute, None))

    def test_fichier_modifie_sur_place_refuse(self):
        (self.t / "dev/réglage").write_text("a")
        self.publier("v1.0.1")
        self.git("hub", "pull", "-q", "origin", "main")
        c = self.publier("v1.0.2")
        self.avancer(entree("v1.0.2"))
        self.relever()
        (self.hub / "ajouté").write_text("non suivi")
        self.assertEqual(installable(self.hub, "v1.0.2"), (c, None))
        (self.hub / "réglage").write_text("modif locale")
        commit, refus = installable(self.hub, "v1.0.2")
        self.assertIsNone(commit)
        self.assertIn("modifiés sur cette machine (réglage)", refus)
        # Construction à refaire : même contrôle, la modification partirait dedans.
        self.git("hub", "merge", "-q", "--ff-only", c)
        self.git("hub", "update-ref", "refs/rtkc/maj-avant", self.a)
        self.assertIn("modifiés sur cette machine", installable(self.hub, "v1.0.2")[1])

    def test_code_d_avant_remis_a_la_main_rien_d_inacheve(self):
        b = self.publier("v1.0.1")
        self.avancer(entree("v1.0.1"))
        self.relever()
        self.git("hub", "update-ref", "refs/rtkc/maj-avant", self.a)
        self.git("hub", "merge", "-q", "--ff-only", b)
        self.assertTrue(self.relever()["unfinished"])
        self.git("hub", "reset", "-q", "--hard", self.a)
        r = self.relever()
        self.assertEqual((r["unfinished"], self.etats(r)), (False, {"v1.0.1": "disponible"}))

    def test_sans_version_installee_lisible_pas_une_lecture_reussie(self):
        self.avancer(entree("v1.0.0"))
        self.git(None, "init", "-q", self.t / "vide")
        self.git("vide", "remote", "add", "origin", "file://%s" % (self.t / "origine"))
        r = self.relever("vide")
        self.assertEqual((r["ok"], r["checked_at"], self.etats(r)), (False, None, {"v1.0.0": "inconnue"}))

    def test_derniere_version_pour_ce_hub(self):
        def lue(ou="hub"):
            self.relever(ou)
            return derniere(str(self.t / ou))
        self.avancer(entree("v1.0.1"))
        self.assertIsNone(lue(), "étiquette hors de la liste : ce hub suit une branche")
        self.avancer(entree("v1.0.0"))
        self.assertEqual(lue(), ("v1.0.0", "v1.0.0"), "rien de plus récent")
        for v in ("v1.0.2", "v1.0.10", "v1.1.0-rc.1", "v1.1.0-rc.2", "v1.2.0"):
            self.publier(v)
        toutes = [entree(v) for v in ("v1.0.0", "v1.0.2", "v1.0.10", "v1.1.0-rc.1", "v1.1.0-rc.2", "v9.0.0")]
        self.avancer(*toutes, entree("v1.2.0", suspendue=True))
        self.assertEqual(lue(), ("v1.0.0", "v1.0.10"), "ni candidate, ni suspendue, ni étiquette absente du dépôt")
        self.cloner("rc", "--branch", "v1.1.0-rc.1")
        self.assertEqual(lue("rc"), ("v1.1.0-rc.1", "v1.1.0-rc.2"))
        self.cloner("haute", "--branch", "v1.2.0")
        self.assertEqual(lue("haute"), ("v1.2.0", "v1.2.0"), "suspendue en place : jamais de recul")
        self.git("haute", "merge", "-q", "--ff-only", "origin/main")
        self.assertIsNone(lue("haute"), "au-delà de la dernière version : ce hub suit une branche")

    def test_derniere_installable_avant_une_plus_haute_d_une_autre_lignee(self):
        self.publier("v1.1.0")
        self.git("dev", "checkout", "-q", "-b", "entretien", self.a)
        for v in ("v1.0.1", "v1.0.2"):
            self.git("dev", "commit", "-q", "--allow-empty", "-m", v)
            self.git("dev", "tag", v)
        self.git("dev", "checkout", "-q", "main")
        self.git("dev", "merge", "-q", "--no-edit", "-s", "ours", "entretien")
        self.git("dev", "push", "-q", "origin", "main", "--tags")
        self.avancer(entree("v1.0.1"), entree("v1.0.2"), entree("v1.1.0"))
        self.cloner("entretenu", "--branch", "v1.0.1")
        self.relever("entretenu")
        self.assertEqual(derniere(str(self.t / "entretenu")), ("v1.0.1", "v1.0.2"))

    def test_derniere_ignore_un_numero_plus_haut_deja_contenu(self):
        self.publier("v2.0.0")
        self.publier("v1.5.0")
        self.avancer(entree("v2.0.0"), entree("v1.5.0"))
        self.cloner("desordre", "--branch", "v1.5.0")
        self.relever("desordre")
        self.assertEqual(derniere(str(self.t / "desordre")), ("v1.5.0", "v1.5.0"))

    def test_derniere_dans_le_doute_ne_dit_pas_que_le_hub_suit_une_branche(self):
        for brut in (b"{", doc(entree("v1.0.0", publiee_le="hier")), doc(entree("v1.0.0"), entree("v1.0.0"))):
            self.avancer(brut=brut)
            self.relever()
            with self.assertRaises(Illisible):
                derniere(str(self.hub))


if __name__ == "__main__":
    unittest.main()
