#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Publication signée du hub : une version n'est acceptée que si SHA256SUMS est signé.

L'essai joue les vrais outils, sans root, sans réseau et sans GitHub :
  - tools/archive_publication.sh fabrique l'archive d'un petit dépôt Git créé pour l'essai ;
  - tools/signature_publication.py signe SHA256SUMS avec une clé jetable ;
  - deploy/verifier-version.sh vérifie : une COPIE du script reçoit la clé publique jetable (ligne
    CLE_PUBLICATION="…"), comme le vrai script porte la vraie clé. L'outil qui signe (Python) et le
    bloc qui vérifie (bash) sont deux écritures distinctes du même format ;
  - tools/version_publication.py refuse une étiquette mal formée ou un numéro déjà dépassé ;
  - le flux .github/workflows/publication.yml est relu : actions fixées par leur empreinte, clé
    privée demandée à un seul endroit, un seul droit d'écriture.

Les clés sont jetables : créées par openssl dans un dossier temporaire au début de l'essai,
effacées à la fin. Le dépôt ne porte aucune clé privée.

Usage : python3 -I deploy/test-signature-publication.py"""
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ICI = pathlib.Path(__file__).resolve().parent
DEPOT = ICI.parent
OUTIL = DEPOT / "tools" / "signature_publication.py"
VERSIONS = DEPOT / "tools" / "version_publication.py"
ARCHIVER = DEPOT / "tools" / "archive_publication.sh"
VERIFIER = ICI / "verifier-version.sh"
CLE_DEPOT = ICI / "cle-publication.pub"
FLUX = DEPOT / ".github" / "workflows" / "publication.yml"
LIGNE_CLE = re.compile(r'(?m)^CLE_PUBLICATION="[^"\n]*"$')
LIGNE_MINIMALE = re.compile(r'(?m)^VERSION_MINIMALE="[^"\n]*"$')
NOM = "rtkc-hub-9.9.9.tar.gz"
ENV_GIT = {**os.environ, "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1",
           "GIT_AUTHOR_NAME": "essai", "GIT_AUTHOR_EMAIL": "essai@example.invalid",
           "GIT_COMMITTER_NAME": "essai", "GIT_COMMITTER_EMAIL": "essai@example.invalid",
           "GIT_AUTHOR_DATE": "2026-01-01T00:00:00Z", "GIT_COMMITTER_DATE": "2026-01-01T00:00:00Z"}


def lancer(*args, **kw):
    return subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=120, check=False, **kw)


def outil(*args):
    return lancer(sys.executable, "-I", OUTIL, *args)


def git(depot, *args):
    p = lancer("git", "-C", depot, "-c", "commit.gpgsign=false", "-c", "init.defaultBranch=main", *args, env=ENV_GIT)
    assert p.returncode == 0, p.stderr
    return p.stdout


class Publication(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._d = tempfile.TemporaryDirectory(prefix="essai-publication-hub-")
        cls.d = pathlib.Path(cls._d.name)
        cls.rang = 0
        ancien = os.umask(0o077)
        try:
            cls.cles = {}
            for nom in ("a", "b"):
                prive = cls.d / f"{nom}.pem"
                subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", str(prive)], check=True, capture_output=True)
                p = outil("cle-publique", "--cle-privee", prive)
                assert p.returncode == 0, p.stderr
                cls.cles[nom] = (prive, p.stdout.strip())
        finally:
            os.umask(ancien)
        # Petit dépôt Git : l'archive de la version de référence en sort par le vrai outil.
        cls.source = cls.d / "source"
        (cls.source / "tools").mkdir(parents=True)
        (cls.source / "deploy").mkdir()
        shutil.copy(ARCHIVER, cls.source / "tools" / "archive_publication.sh")
        (cls.source / "deploy" / "install.sh").write_text("#!/bin/sh\necho installation\n")
        (cls.source / "README.md").write_text("# Dépôt d'essai\n")
        (cls.source / ".gitattributes").write_text("*.sh text eol=lf\n")
        git(cls.source, "init", "-q")
        git(cls.source, "add", "-A")
        git(cls.source, "commit", "-q", "-m", "essai")
        git(cls.source, "tag", "v9.9.9")
        cls.ref = cls.d / "reference"
        cls.ref.mkdir()
        p = lancer("bash", cls.source / "tools" / "archive_publication.sh", "9.9.9", cls.ref)
        assert p.returncode == 0, p.stderr
        cls.sha = hashlib.sha256((cls.ref / NOM).read_bytes()).hexdigest()
        assert p.stdout.strip() == f"{cls.sha}  {NOM}", p.stdout
        (cls.ref / "SHA256SUMS").write_text(f"{cls.sha}  {NOM}\n")
        cls.signer(cls.ref, "a")

    @classmethod
    def tearDownClass(cls):
        cls._d.cleanup()

    @classmethod
    def signer(cls, dossier, cle):
        p = outil("signer", "--cle-privee", cls.cles[cle][0], "--fichier", dossier / "SHA256SUMS",
                  "--sortie", dossier / "SHA256SUMS.sig")
        assert p.returncode == 0, p.stderr

    def neuf(self, nom):
        """Chemin libre dans le dossier temporaire de l'essai."""
        type(self).rang += 1
        return self.d / f"{self.rang:03d}-{nom}"

    def version(self, nom="version"):
        """Copie de la version de référence, à abîmer."""
        d = self.neuf(nom)
        shutil.copytree(self.ref, d)
        return d

    def script(self, cle="a", texte=None, minimale=None):
        """Copie de verifier-version.sh où la clé publique jetable remplace celle du dépôt."""
        t = VERIFIER.read_text(encoding="utf-8")
        valeur = self.cles[cle][1] if texte is None else texte
        t, n = LIGNE_CLE.subn(lambda _: f'CLE_PUBLICATION="{valeur}"', t)
        self.assertEqual(n, 1)
        if minimale is not None:
            t, n = LIGNE_MINIMALE.subn(lambda _: f'VERSION_MINIMALE="{minimale}"', t)
            self.assertEqual(n, 1)
        p = self.neuf("verifier-version.sh")
        p.write_text(t, encoding="utf-8")
        return p

    def verifier(self, dossier, nom=NOM, **reglages):
        return lancer("bash", self.script(**reglages), dossier / nom)

    def refuse(self, p, raison):
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn(raison, p.stderr)
        self.assertIn("REFUS : n'installez pas ce fichier.", p.stderr)
        self.assertNotIn("vérifiée", p.stdout)

    # ---- ce qui doit passer ----------------------------------------------------------------

    def test_version_bien_signee_acceptee_et_rien_n_est_modifie(self):
        d = self.version()
        avant = {f.name: f.read_bytes() for f in d.iterdir()}
        p = self.verifier(d)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.strip(),
                         f"signature de publication vérifiée (clé {self.cles['a'][1]}), empreinte de {NOM} vérifiée")
        self.assertEqual({f.name: f.read_bytes() for f in d.iterdir()}, avant)

    def test_appel_depuis_un_autre_dossier_et_sha256sums_a_plusieurs_lignes(self):
        d = self.version()
        (d / "SHA256SUMS").write_text(f"{'0' * 64}  autre-fichier.txt\n{self.sha} *{NOM}\n")
        self.signer(d, "a")
        p = lancer("bash", self.script(), pathlib.Path(d.name) / NOM, cwd=d.parent)
        self.assertEqual(p.returncode, 0, p.stderr)

    def test_signature_verifiable_par_openssl_seul(self):
        """La marche à suivre « à la main » de docs/publication.md § 5, telle quelle."""
        d = self.version()
        commandes = (
            "set -eu\n"
            f"cle='{self.cles['a'][1]}'\n"
            "{ printf '\\060\\052\\060\\005\\006\\003\\053\\145\\160\\003\\041\\000'; printf '%s' \"${cle#ed25519:}\" | base64 -d; } > cle-publication.der\n"
            "sed 's/^ed25519://' SHA256SUMS.sig | base64 -d > SHA256SUMS.sig.bin\n"
            "openssl pkeyutl -verify -pubin -inkey cle-publication.der -keyform DER -rawin -in SHA256SUMS -sigfile SHA256SUMS.sig.bin \\\n"
            "  && sha256sum -c --ignore-missing SHA256SUMS\n")
        p = lancer("bash", "-c", commandes, cwd=d)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Signature Verified Successfully", p.stdout)
        self.assertIn(f"{NOM}: OK", p.stdout)

    # ---- signature fausse, fichier modifié ---------------------------------------------------

    def test_signature_d_une_autre_cle_refusee(self):
        d = self.version()
        self.signer(d, "b")
        self.refuse(self.verifier(d), "signature fausse")

    def test_sha256sums_modifie_refuse(self):
        d = self.version()
        with open(d / "SHA256SUMS", "a") as f:
            f.write(f"{'1' * 64}  autre.tar.gz\n")
        self.refuse(self.verifier(d), "signature fausse")

    def test_archive_et_sha256sums_remplaces_ensemble_refuses(self):
        """Qui remplace l'archive et son empreinte, sans la clé privée, est refusé."""
        d = self.version()
        (d / NOM).write_bytes(b"autre contenu")
        (d / "SHA256SUMS").write_text(f"{hashlib.sha256(b'autre contenu').hexdigest()}  {NOM}\n")
        self.refuse(self.verifier(d), "signature fausse")

    def test_archive_modifiee_refusee(self):
        d = self.version()
        octets = bytearray((d / NOM).read_bytes())
        octets[-1] ^= 1
        (d / NOM).write_bytes(bytes(octets))
        self.refuse(self.verifier(d), "empreinte SHA-256 fausse")

    def test_signature_absente_refusee(self):
        d = self.version()
        (d / "SHA256SUMS.sig").unlink()
        self.refuse(self.verifier(d), "signature absente")

    def test_sha256sums_absent_ou_vide_refuse(self):
        d = self.version()
        (d / "SHA256SUMS").write_text("")
        self.refuse(self.verifier(d), "SHA256SUMS absent ou vide")
        (d / "SHA256SUMS").unlink()
        self.refuse(self.verifier(d), "SHA256SUMS absent ou vide")

    def test_signature_mal_formee_refusee(self):
        bonne = (self.ref / "SHA256SUMS.sig").read_text().strip()
        for nom, texte in (("vide", ""), ("tronquée", bonne[:60] + "\n"), ("sans préfixe", bonne[len("ed25519:"):] + "\n"),
                           ("deux lignes", bonne + "\n" + bonne + "\n"), ("suivie d'un texte", bonne + " x\n"),
                           ("fichier binaire", "\x00" * 96)):
            with self.subTest(nom):
                d = self.version()
                (d / "SHA256SUMS.sig").write_text(texte)
                self.refuse(self.verifier(d), "signature mal formée")

    def test_archive_non_inscrite_ou_inscrite_deux_fois_refusee(self):
        for nom, texte in (("non inscrite", f"{self.sha}  rtkc-hub-9.9.8.tar.gz\n"),
                           ("inscrite deux fois", f"{self.sha}  {NOM}\n{'0' * 64}  {NOM}\n")):
            with self.subTest(nom):
                d = self.version()
                (d / "SHA256SUMS").write_text(texte)
                self.signer(d, "a")
                self.refuse(self.verifier(d), "absente de SHA256SUMS, ou inscrite plusieurs fois")

    def test_nom_d_archive_inattendu_refuse(self):
        """L'archive « Source code » de GitHub, ou une version mal écrite, n'est jamais acceptée."""
        for nom in ("v9.9.9.tar.gz", "rtkc-hub-v9.9.9.tar.gz", "rtkc-hub-9.9.9-rc1.tar.gz", "rtkc-hub-9.9.tar.gz",
                    "rtkc-hub-9.9.9.zip", "rtkc-hub-9.9.9-essai.tar.gz"):
            with self.subTest(nom):
                d = self.version()
                (d / NOM).rename(d / nom)
                (d / "SHA256SUMS").write_text(f"{self.sha}  {nom}\n")
                self.signer(d, "a")
                self.refuse(self.verifier(d, nom=nom), "nom inattendu")

    def test_fichier_absent(self):
        p = lancer("bash", self.script(), self.d / "absent" / NOM)
        self.assertEqual(p.returncode, 1)
        self.assertIn("fichier absent", p.stderr)

    # ---- clé absente -----------------------------------------------------------------------

    def test_script_sans_cle_refuse_tout(self):
        self.refuse(self.verifier(self.version(), texte=""), "ne porte pas de clé de publication")

    def test_script_a_cle_mal_formee_refuse_tout(self):
        for texte in (self.cles["a"][1][:-3], self.cles["a"][1][len("ed25519:"):], "ed25519:" + "A" * 50):
            with self.subTest(texte):
                self.refuse(self.verifier(self.version(), texte=texte), "clé de publication du script mal formée")

    def test_depot_sans_cle_publique_aucune_version(self):
        """Ce que le flux lance avant de signer : sans clé publique dans le dépôt, refus."""
        faux = self.neuf("depot")
        (faux / "deploy").mkdir(parents=True)
        t = LIGNE_CLE.sub('CLE_PUBLICATION=""', VERIFIER.read_text(encoding="utf-8"))
        (faux / "deploy" / "verifier-version.sh").write_text(t, encoding="utf-8")
        p = outil("depot", "--exiger", faux)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("aucune version n'est créée sans clé de publication", p.stdout)
        self.assertEqual(outil("depot", faux).returncode, 0)

    def test_signer_sans_cle_privee_ou_avec_une_autre_cle_refuse(self):
        """Secret absent, vide, ou qui n'est pas la clé du dépôt : rien n'est signé."""
        d = self.version()
        (d / "SHA256SUMS.sig").unlink()
        pub = self.neuf("a.pub")
        pub.write_text(self.cles["a"][1] + "\n")
        vide = self.neuf("vide.pem")
        vide.write_text("\n")
        vide.chmod(0o600)
        for nom, prive, raison in (("absente", self.d / "absente.pem", "fichier illisible"),
                                   ("vide", vide, "openssl ne la lit pas"),
                                   ("autre clé", self.cles["b"][0], "n'est pas celle de la clé publique")):
            with self.subTest(nom):
                p = outil("signer", "--cle-privee", prive, "--cle-publique", pub, "--fichier", d / "SHA256SUMS",
                          "--sortie", d / "SHA256SUMS.sig")
                self.assertEqual(p.returncode, 1, p.stdout)
                self.assertIn(raison, p.stderr)
                self.assertFalse((d / "SHA256SUMS.sig").exists())

    # ---- version antérieure ----------------------------------------------------------------

    def test_version_anterieure_a_la_version_minimale_refusee(self):
        for minimale in ("9.9.10", "9.10.0", "10.0.0"):
            with self.subTest(minimale):
                self.refuse(self.verifier(self.version(), minimale=minimale), "antérieure à la version minimale")

    def test_version_egale_ou_posterieure_a_la_version_minimale_acceptee(self):
        for minimale in ("9.9.9", "9.9.9-rc.3", "9.9.8", "1.0.0"):
            with self.subTest(minimale):
                p = self.verifier(self.version(), minimale=minimale)
                self.assertEqual(p.returncode, 0, p.stderr)

    def test_ordre_des_versions_candidates(self):
        """rc.9 vient avant rc.10, et toute candidate avant la version définitive."""
        nom = "rtkc-hub-9.9.9-rc.9.tar.gz"
        for minimale, acceptee in (("9.9.9-rc.10", False), ("9.9.9", False), ("9.9.9-rc.9", True), ("9.9.9-rc.2", True)):
            with self.subTest(minimale):
                d = self.version()
                (d / NOM).rename(d / nom)
                (d / "SHA256SUMS").write_text(f"{self.sha}  {nom}\n")
                self.signer(d, "a")
                p = self.verifier(d, nom=nom, minimale=minimale)
                if acceptee:
                    self.assertEqual(p.returncode, 0, p.stderr)
                else:
                    self.refuse(p, "antérieure à la version minimale")

    def test_version_minimale_mal_formee_refuse_tout(self):
        for minimale in ("9.9", "v9.9.9", "9.9.9-rc1"):
            with self.subTest(minimale):
                self.refuse(self.verifier(self.version(), minimale=minimale), "version minimale du script mal formée")

    # ---- étiquettes ------------------------------------------------------------------------

    def test_etiquette_mal_formee_refusee(self):
        n = (DEPOT / "c" / "rtkc-hub" / "VERSION").read_text().strip()
        for etiquette in (f"v{n}-rc1", f"v{n}-rc.0", f"hub-v{n}", f"{n}", f"V{n}", "v1.0", f"v{n}-beta.1", "v"):
            with self.subTest(etiquette):
                p = lancer(sys.executable, "-I", VERSIONS, f"refs/tags/{etiquette}")
                self.assertEqual(p.returncode, 1, p.stdout)
                self.assertIn("REFUS", p.stderr)
                self.assertEqual(p.stdout, "")

    def test_etiquette_d_un_autre_numero_ou_d_un_numero_depasse_refusee(self):
        n = (DEPOT / "c" / "rtkc-hub" / "VERSION").read_text().strip()
        x, y, z = (int(v) for v in n.split("."))
        p = lancer(sys.executable, "-I", VERSIONS, f"refs/tags/v{x}.{y}.{z + 1}")
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn(f"vaut {n}", p.stderr)
        p = lancer(sys.executable, "-I", VERSIONS, f"refs/tags/v{n}", "--numero-main", f"{x}.{y}.{z + 1}")
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("antérieure", p.stderr)

    def test_branche_essai_a_blanc(self):
        p = lancer(sys.executable, "-I", VERSIONS, "refs/heads/main")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("publier=false", p.stdout.split())
        self.assertIn("etiquette=", p.stdout.split())

    # ---- archive ---------------------------------------------------------------------------

    def test_archive_reproductible_et_complete(self):
        d = self.neuf("archive")
        d.mkdir()
        p = lancer("bash", self.source / "tools" / "archive_publication.sh", "9.9.9", d, "HEAD")
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout.strip(), f"{self.sha}  {NOM}")
        self.assertEqual([f.name for f in d.iterdir()], [NOM])
        contenu = lancer("tar", "-tzf", d / NOM).stdout.split("\n")
        fichiers = sorted(x for x in contenu if x and not x.endswith("/"))
        suivis = sorted("rtkc-hub-9.9.9/" + x for x in git(self.source, "ls-files").split("\n") if x)
        self.assertEqual(fichiers, suivis)

    def test_archive_refus(self):
        d = self.neuf("archive-refus")
        d.mkdir()
        script = self.source / "tools" / "archive_publication.sh"
        for version in ("9.9", "v9.9.9", "9.9.9-rc1", "9.9.9/..", ""):
            with self.subTest(version):
                p = lancer("bash", script, version, d)
                self.assertEqual(p.returncode, 1, p.stdout)
        p = lancer("bash", script, "9.9.9", d, "revision-inconnue")
        self.assertEqual(p.returncode, 1)
        self.assertIn("révision inconnue", p.stderr)
        self.assertEqual(list(d.iterdir()), [])

    def test_archive_refuse_un_export_incomplet(self):
        copie = self.neuf("source-export-ignore")
        shutil.copytree(self.source, copie)
        (copie / ".gitattributes").write_text("*.sh text eol=lf\nREADME.md export-ignore\n")
        git(copie, "commit", "-q", "-a", "-m", "export incomplet")
        d = self.neuf("archive-export-ignore")
        d.mkdir()
        p = lancer("bash", copie / "tools" / "archive_publication.sh", "9.9.9", d)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("change le contenu de l'export", p.stderr)
        self.assertEqual(list(d.iterdir()), [])

    def test_clone_sur_l_etiquette_compare_a_l_archive(self):
        """docs/publication.md § 5 : un clone posé sur l'étiquette se compare à l'archive vérifiée."""
        d = self.neuf("clone")
        d.mkdir()
        p = lancer("git", "-c", "advice.detachedHead=false", "clone", "-q", "--branch", "v9.9.9",
                   self.source, d / "rtkc-hub", env=ENV_GIT)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(lancer("tar", "xzf", self.ref / NOM, "-C", d).returncode, 0)
        compare = ("diff", "-r", "--exclude=.git", "rtkc-hub-9.9.9", "rtkc-hub")
        p = lancer(*compare, cwd=d)
        self.assertEqual((p.returncode, p.stdout), (0, ""), p.stderr)
        with open(d / "rtkc-hub" / "deploy" / "install.sh", "a") as f:
            f.write("echo ajout\n")
        p = lancer(*compare, cwd=d)
        self.assertEqual(p.returncode, 1)
        self.assertIn("install.sh", p.stdout)

    # ---- le dépôt réel ---------------------------------------------------------------------

    def test_le_vrai_script_porte_la_cle_du_depot(self):
        cle = CLE_DEPOT.read_text(encoding="ascii")
        self.assertRegex(cle, r"\Aed25519:[A-Za-z0-9+/]{43}=\n\Z")
        p = lancer("bash", VERIFIER, "--cle")
        self.assertEqual((p.returncode, p.stdout), (0, cle))
        self.assertIn(cle.strip(), (DEPOT / "docs" / "publication.md").read_text(encoding="utf-8"))
        p = outil("depot", "--exiger")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)

    def test_le_vrai_script_refuse_une_version_signee_par_une_cle_jetable(self):
        p = lancer("bash", VERIFIER, self.version() / NOM)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("signature fausse", p.stderr)

    def test_aucune_cle_privee_dans_le_depot(self):
        p = lancer("git", "-C", DEPOT, "grep", "-l", "-I", "-e", "-----BEGIN .*PRIVATE KEY-----", "--",
                   "deploy/cle-publication.pub", "deploy/verifier-version.sh", "tools", "docs/publication.md",
                   "docs/notes-de-version", ".github/workflows/publication.yml")
        self.assertEqual((p.returncode, p.stdout), (1, ""), p.stdout)

    def test_flux_de_publication(self):
        """Garde-fous lus dans le texte du flux (sans bibliothèque YAML)."""
        lignes = FLUX.read_text(encoding="utf-8").split("\n")
        code = "\n".join(x for x in lignes if not x.lstrip().startswith("#"))
        actions = re.findall(r"(?m)^\s*(?:- )?uses:\s*(\S+)", code)
        self.assertGreaterEqual(len(actions), 4)
        for a in actions:
            self.assertRegex(a, r"\Aactions/[a-z-]+@[0-9a-f]{40}\Z")
        self.assertNotIn("pull_request", code)
        self.assertRegex(code, r"(?m)^on:\n  push:\n    tags: \['v\*'\]\n  workflow_dispatch:\n\npermissions:\n  contents: read\n")
        self.assertEqual(len(re.findall(r"(?m)^\s*environment:", code)), 1)
        self.assertEqual(len(re.findall(r"contents: write", code)), 1)
        self.assertEqual(len(re.findall(r"\$\{\{\s*secrets\.", code)), 1)
        self.assertEqual(len(re.findall(r"CLE_PRIVEE: \$\{\{ secrets\.CLE_PUBLICATION_HUB \}\}", code)), 1)
        self.assertNotIn("set -x", code)
        self.assertNotRegex(code, r"echo[^\n]*\$\{?CLE_PRIVEE")
        # Le brouillon est la seule tâche rattachée à l'environnement, et elle ne publie pas.
        brouillon = code[code.index("\n  brouillon:"):]
        self.assertIn("environment: publication", brouillon)
        self.assertIn("contents: write", brouillon)
        self.assertIn("--draft", brouillon)
        self.assertNotIn("--draft=false", code)


if __name__ == "__main__":
    unittest.main(verbosity=1)
