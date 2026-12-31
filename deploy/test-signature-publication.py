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
INSTALLEUR = ICI / "installer-debian.sh"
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
        for script in (VERIFIER, INSTALLEUR):
            t = LIGNE_CLE.sub('CLE_PUBLICATION=""', script.read_text(encoding="utf-8"))
            (faux / "deploy" / script.name).write_text(t, encoding="utf-8")
        p = outil("depot", "--exiger", faux)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("aucune version n'est créée sans clé de publication", p.stdout)
        self.assertEqual(outil("depot", faux).returncode, 0)

    def test_depot_un_script_porte_une_autre_cle(self):
        """Les vrais scripts, avec la clé du dépôt : acceptés ; l'un des deux avec une autre clé : refus."""
        faux = self.neuf("depot")
        (faux / "deploy").mkdir(parents=True)
        (faux / "docs").mkdir()
        shutil.copy(CLE_DEPOT, faux / "deploy")
        shutil.copy(DEPOT / "docs" / "publication.md", faux / "docs")
        for autre in (None, VERIFIER, INSTALLEUR):
            with self.subTest(autre and autre.name):
                for script in (VERIFIER, INSTALLEUR):
                    t = script.read_text(encoding="utf-8")
                    if script == autre:
                        t = LIGNE_CLE.sub(f'CLE_PUBLICATION="{self.cles["a"][1]}"', t)
                    (faux / "deploy" / script.name).write_text(t, encoding="utf-8")
                p = outil("depot", "--exiger", faux)
                if autre is None:
                    self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
                else:
                    self.assertEqual(p.returncode, 1, p.stdout)
                    self.assertIn(f"deploy/{autre.name} : la clé du script n'est pas celle de", p.stdout)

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

    def test_archive_refuse_un_attribut_qui_reecrit_les_fichiers(self):
        """« git archive » applique ident, eol=crlf, filter, working-tree-encoding : l'archive ne
        serait plus l'arbre du commit. Chacun est refusé, où que soit le fichier .gitattributes."""
        refuses = {
            "ident": ("README.md ident\n", ""),
            "eol=crlf": ("*.md text eol=crlf\n", ""),
            "filter": ("*.md filter=essai\n", ""),
            "working-tree-encoding": ("*.md text working-tree-encoding=UTF-16\n", ""),
            "export-subst": ("README.md export-subst\n", ""),
            "macro": ("[attr]essai ident\n", ""),
            "après un commentaire": ("# commentaire\n  README.md\tident\n", ""),
            "dans un sous-dossier": ("", "install.sh ident\n"),
        }
        for nom, (racine, sous) in refuses.items():
            with self.subTest(nom):
                copie = self.neuf("source-attribut")
                shutil.copytree(self.source, copie)
                (copie / ".gitattributes").write_text("*.sh text eol=lf\n" + racine)
                if sous:
                    (copie / "deploy" / ".gitattributes").write_text(sous)
                git(copie, "add", ".gitattributes", "deploy")
                git(copie, "commit", "-q", "-m", "attribut")
                d = self.neuf("archive-attribut")
                d.mkdir()
                p = lancer("bash", copie / "tools" / "archive_publication.sh", "9.9.9", d)
                self.assertEqual(p.returncode, 1, p.stdout)
                self.assertIn("change le contenu de l'export", p.stderr)
                self.assertEqual(list(d.iterdir()), [])

    def test_archive_accepte_les_attributs_sans_effet_sur_l_export(self):
        """Commentaire qui cite un attribut, attribut retiré, fins de ligne LF, octets tels quels :
        acceptés, et les fichiers de l'archive sont ceux du commit, octet pour octet."""
        copie = self.neuf("source-attributs-permis")
        shutil.copytree(self.source, copie)
        (copie / ".gitattributes").write_text(
            "# pas de ident ni de eol=crlf ici, ni export-ignore\n*.sh text eol=lf\nREADME.md -ident !filter\n"
            "deploy/** -text -eol\n*.md text\n")
        git(copie, "commit", "-q", "-a", "-m", "attributs permis")
        d = self.neuf("archive-attributs-permis")
        d.mkdir()
        p = lancer("bash", copie / "tools" / "archive_publication.sh", "9.9.9", d)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(lancer("tar", "xzf", d / NOM, "-C", d).returncode, 0)
        for f in git(copie, "ls-files").split("\n"):
            if f:
                self.assertEqual((d / "rtkc-hub-9.9.9" / f).read_bytes(), (copie / f).read_bytes(), f)

    def test_archive_refuse_des_attributs_illisibles(self):
        """Une erreur de « git grep » (code supérieur à 1) n'est pas prise pour « rien trouvé »."""
        d = self.neuf("archive-git-en-panne")
        d.mkdir()
        faux = self.neuf("faux-git")
        faux.mkdir()
        (faux / "git").write_text('#!/bin/sh\nfor a in "$@"; do [ "$a" = grep ] && exit 2; done\nexec /usr/bin/git "$@"\n')
        (faux / "git").chmod(0o755)
        p = lancer("bash", self.source / "tools" / "archive_publication.sh", "9.9.9", d,
                   env={**ENV_GIT, "PATH": f"{faux}:{os.environ.get('PATH', '/usr/bin:/bin')}"})
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertIn("illisibles", p.stderr)
        self.assertEqual(list(d.iterdir()), [])

    def test_clone_sur_l_etiquette_compare_a_l_archive(self):
        """docs/publication.md § 5 : un clone posé sur l'étiquette se compare à l'archive vérifiée."""
        d = self.neuf("clone")
        d.mkdir()
        p = lancer("git", "-c", "advice.detachedHead=false", "clone", "-q", "--branch", "v9.9.9",
                   self.source, d / "rtkc-hub", env=ENV_GIT)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(lancer("tar", "xzf", self.ref / NOM, "-C", d).returncode, 0)
        # Les commandes de la page, telles qu'elle les écrit (au numéro de version près).
        page = (DEPOT / "docs" / "publication.md").read_text(encoding="utf-8")
        i = page.index("diff -r --no-dereference --exclude=.git rtkc-hub-1.0.0-rc.1 rtkc-hub")
        commande = page[i:page.index("\n", page.index('&& echo "identiques"', i))].replace("1.0.0-rc.1", "9.9.9")
        self.assertEqual(commande.count("\n"), 3)
        compare = ("bash", "-c", commande)
        (d / "rtkc-hub" / "deploy" / "install.sh").chmod(0o755)
        (d / "rtkc-hub-9.9.9" / "deploy" / "install.sh").chmod(0o755)
        p = lancer(*compare, cwd=d)
        self.assertEqual((p.returncode, p.stdout), (0, "identiques\n"), p.stderr)
        # Un fichier devenu exécutable dans le clone : « diff -r » seul ne le verrait pas.
        (d / "rtkc-hub" / "README.md").chmod(0o755)
        p = lancer(*compare, cwd=d)
        self.assertEqual(p.returncode, 1)
        self.assertIn("README.md", p.stdout)
        self.assertNotIn("identiques", p.stdout)
        (d / "rtkc-hub" / "README.md").chmod(0o644)
        # Un fichier remplacé par un lien vers un fichier de même contenu : vu, sans suivre le lien.
        (d / "copie").write_bytes((d / "rtkc-hub" / "README.md").read_bytes())
        (d / "rtkc-hub" / "README.md").unlink()
        (d / "rtkc-hub" / "README.md").symlink_to(d / "copie")
        p = lancer(*compare, cwd=d)
        self.assertEqual(p.returncode, 1)
        self.assertNotIn("identiques", p.stdout)
        (d / "rtkc-hub" / "README.md").unlink()
        shutil.copy(d / "copie", d / "rtkc-hub" / "README.md")
        self.assertEqual(lancer(*compare, cwd=d).returncode, 0)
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
        self.assertNotRegex(code, r"(?:echo|cat|printf)[^\n>]*\$\{?(?:CLE_PRIVEE|cle)\b[^\n>]*$")
        self.assertNotIn("| tee", code)
        # Le brouillon est la seule tâche rattachée à l'environnement, et elle ne publie pas.
        version, archive, brouillon = self.taches(code)
        self.assertIn("environment: publication", brouillon)
        self.assertIn("contents: write", brouillon)
        self.assertIn("--draft", brouillon)
        self.assertNotIn("--draft=false", code)
        for tache in (version, archive):
            self.assertNotIn("environment:", tache)
            self.assertNotIn("secrets.", tache)
            self.assertNotIn("write", tache)

    @staticmethod
    def taches(code):
        """Texte des trois tâches du flux, dans l'ordre : version, archive, brouillon."""
        i, j, k = (code.index(f"\n  {nom}:\n") for nom in ("version", "archive", "brouillon"))
        assert i < j < k
        return code[i:j], code[j:k], code[k:]

    def flux(self):
        lignes = FLUX.read_text(encoding="utf-8").split("\n")
        return "\n".join(x for x in lignes if not x.lstrip().startswith("#"))

    def ordre(self, texte, *morceaux):
        """Chaque morceau est présent une seule fois, et dans cet ordre."""
        places = []
        for m in morceaux:
            self.assertEqual(texte.count(m), 1, f"attendu une fois dans le flux : {m!r}")
            places.append(texte.index(m))
        self.assertEqual(places, sorted(places), f"ordre attendu : {morceaux!r}")

    def test_flux_garde_fous_de_la_tache_version(self):
        """Retirer un de ces contrôles du flux fait échouer l'essai."""
        version, _, _ = self.taches(self.flux())
        self.ordre(version,
                   'python3 -I tools/version_publication.py "$REFERENCE" > "$RUNNER_TEMP/version.txt"',
                   "python3 -I tools/signature_publication.py depot --exiger",
                   "python3 -I deploy/test-signature-publication.py",
                   'gh api "repos/$GH_REPO/environments/publication" > "$RUNNER_TEMP/environnement.json"',
                   'gh api "repos/$GH_REPO/environments/publication/deployment-branch-policies?per_page=100" > "$RUNNER_TEMP/politiques.json"',
                   'if ! python3 -I tools/environnement_publication.py "$RUNNER_TEMP/environnement.json" "$RUNNER_TEMP/politiques.json"; then',
                   'if ! git merge-base --is-ancestor "$GITHUB_SHA" refs/remotes/origin/main; then',
                   'if ! python3 -I tools/version_publication.py "$REFERENCE" --numero-main "$numero_main" > /dev/null; then',
                   "if ! git ls-remote --tags origin 'refs/tags/v*' > \"$RUNNER_TEMP/etiquettes.txt\"; then",
                   'if ! python3 -I tools/version_publication.py "$REFERENCE" --numero-main "$numero_main" --etiquettes "$RUNNER_TEMP/etiquettes.txt" > /dev/null; then')
        # Chaque refus arrête la tâche : « exit 1 » dans les lignes qui suivent le contrôle.
        for controle in ("environnement_publication.py \"$RUNNER_TEMP", "merge-base --is-ancestor", '--numero-main "$numero_main" >',
                         "ls-remote --tags", "--etiquettes"):
            suite = version[version.index(controle):].split("\n")[1:4]
            self.assertTrue(any(x.strip() == "exit 1" for x in suite), controle)
        self.assertIn("    if: steps.version.outputs.publier == 'true'\n", version)
        self.assertEqual(version.count('if [ "$PUBLIER" = true ]; then'), 2)
        self.assertIn("fetch-depth: 0", version)
        self.assertEqual(self.flux().count("persist-credentials: false"), 3)

    def test_flux_garde_fous_de_la_tache_archive(self):
        _, archive, _ = self.taches(self.flux())
        self.ordre(archive,
                   'test "$(git rev-parse HEAD)" = "$GITHUB_SHA"',
                   'tools/archive_publication.sh "$VERSION" "$RUNNER_TEMP/sortie" "$GITHUB_SHA" > "$RUNNER_TEMP/empreinte.txt"',
                   "grep -Eqx '[0-9a-f]{64}'",
                   'echo "sha=$sha" >> "$GITHUB_OUTPUT"',
                   "if: needs.version.outputs.publier == 'true'",
                   "retention-days: 1")
        self.assertIn("    needs: version\n", archive)

    def test_flux_garde_fous_de_la_tache_brouillon(self):
        """L'ordre compte : archive reprise avant le dépôt, contrôles avant la clé, vérification
        avant la création, et la création reste un brouillon."""
        _, _, brouillon = self.taches(self.flux())
        self.assertIn("    needs: [version, archive]\n    if: needs.version.outputs.publier == 'true'\n", brouillon)
        self.ordre(brouillon,
                   "uses: actions/download-artifact@",
                   "sha256sum -c SHA256SUMS",
                   "uses: actions/checkout@",
                   'test "$(git rev-parse HEAD)" = "$GITHUB_SHA"',
                   'python3 -I tools/version_publication.py "$REFERENCE" > "$RUNNER_TEMP/version.txt"',
                   'grep -Fx "publier=true" "$RUNNER_TEMP/version.txt"',
                   'tools/archive_publication.sh "$VERSION" "$RUNNER_TEMP/refait" "$GITHUB_SHA"',
                   'if ! cmp "$RUNNER_TEMP/refait/rtkc-hub-$VERSION.tar.gz" "$RUNNER_TEMP/version/rtkc-hub-$VERSION.tar.gz"; then',
                   'gh api "repos/$GH_REPO/environments/publication" > "$RUNNER_TEMP/environnement.json"',
                   'gh api "repos/$GH_REPO/environments/publication/deployment-branch-policies?per_page=100" > "$RUNNER_TEMP/politiques.json"',
                   'if ! python3 -I tools/environnement_publication.py "$RUNNER_TEMP/environnement.json" "$RUNNER_TEMP/politiques.json"; then',
                   "CLE_PRIVEE: ${{ secrets.CLE_PUBLICATION_HUB }}",
                   'cle="$CLE_PRIVEE"\n          unset CLE_PRIVEE\n',
                   "if ! /usr/bin/python3 -I tools/signature_publication.py depot --exiger; then",
                   'if [ -z "$cle" ]; then',
                   "trap 'rm -rf -- \"$dossier\"' EXIT",
                   'printf \'%s\\n\' "$cle" > "$dossier/cle.pem"',
                   'if ! /usr/bin/python3 -I tools/signature_publication.py signer --cle-privee "$dossier/cle.pem"',
                   "python3 -I tools/signature_publication.py verifier --cle-publique deploy/cle-publication.pub",
                   'bash deploy/verifier-version.sh "$RUNNER_TEMP/version/rtkc-hub-$VERSION.tar.gz"',
                   'if [ "$pointe" != "$GITHUB_SHA" ]; then',
                   'gh release create "$ETIQUETTE" "${options[@]}"')
        self.assertIn('options=(--draft --verify-tag ', brouillon)
        self.assertIn("--cle-publique deploy/cle-publication.pub \\\n", brouillon)
        # Le secret n'entre que dans l'étape de signature, et en sort avant le premier programme.
        signature = self.etape("Signature de SHA256SUMS")
        debut = signature.split("\n")[:3]
        self.assertEqual([x.strip() for x in debut], ["set -eu", 'cle="$CLE_PRIVEE"', "unset CLE_PRIVEE"])
        self.assertNotIn("export cle", signature)
        self.assertNotIn("set -a", signature)
        self.assertEqual(self.flux().count("CLE_PRIVEE"), 3)
        self.assertEqual(signature.count("CLE_PRIVEE"), 2)

    def etape(self, nom):
        """Le script (« run: | ») de l'étape de ce nom, tel que bash le reçoit."""
        texte = FLUX.read_text(encoding="utf-8")
        i = texte.index(f"      - name: {nom}\n")
        i = texte.index("        run: |\n", i) + len("        run: |\n")
        lignes = []
        for ligne in texte[i:].split("\n"):
            if ligne.strip() and not ligne.startswith("          "):
                break
            lignes.append(ligne[10:])
        return "\n".join(lignes).rstrip("\n") + "\n"

    def signature_du_flux(self, secret):
        """Joue l'étape « Signature de SHA256SUMS » du flux, avec ce secret, hors de GitHub."""
        d = self.neuf("etape-signature")
        (d / "version").mkdir(parents=True)
        shutil.copy(self.ref / "SHA256SUMS", d / "version" / "SHA256SUMS")
        p = lancer("bash", "--noprofile", "--norc", "-e", "-c", self.etape("Signature de SHA256SUMS"), cwd=DEPOT,
                   env={"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "RUNNER_TEMP": str(d),
                        "GITHUB_WORKSPACE": str(DEPOT), "CLE_PRIVEE": secret})
        return p, d

    def test_flux_etape_de_signature_refuse_sans_secret(self):
        """Tant que le secret CLE_PUBLICATION_HUB manque : refus dit, rien d'écrit."""
        p, d = self.signature_du_flux("")
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn("::error::secret CLE_PUBLICATION_HUB vide ou absent", p.stdout)
        self.assertEqual(sorted(x.name for x in d.rglob("*")), ["SHA256SUMS", "version"])

    def test_flux_etape_de_signature_refuse_une_autre_cle(self):
        """Une clé privée qui n'est pas celle de deploy/cle-publication.pub : rien n'est signé, la
        clé n'est ni affichée ni laissée sur le disque."""
        prive = self.cles["a"][0].read_text(encoding="ascii")
        p, d = self.signature_du_flux(prive)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn("::error::signature impossible", p.stdout)
        self.assertEqual(sorted(x.name for x in d.rglob("*")), ["SHA256SUMS", "version"])
        corps = "".join(prive.strip().split("\n")[1:-1])
        self.assertNotIn(corps, p.stdout + p.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=1)
