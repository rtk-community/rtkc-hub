#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Composants tiers compilés : chacun a sa ligne dans THIRD_PARTY.md.

Un composant tiers compilé est une source d'un autre projet que nos fichiers de construction
récupèrent par git pour la compiler : Dockerfile, scripts shell, Makefile, workflows de la CI.
Deux formes sont reconnues :

  - une paire « ARG NOM_REPO=adresse » et « ARG NOM_COMMIT=empreinte » (ou NOM_REF, NOM_TAG,
    NOM_VERSION) dans un même Dockerfile ;
  - une commande « git clone » ou « git fetch » qui écrit l'adresse en clair.

Nos propres dépôts (rtk-community) ne comptent pas. Les crates Rust (Cargo.lock,
deny.toml), les paquets apt, pip et npm et les actions GitHub ne sont pas couverts ici.

Chaque adresse trouvée doit être dans la section « Composants tiers compilés » de THIRD_PARTY.md :
soit dans son tableau, avec chaque commit épinglé écrit en entier dans la ligne de ce dépôt ;
soit dans la liste « À inventorier » (composant connu, pas encore relevé). Une ligne du tableau
dont le commit n'est plus employé, ou une entrée de la liste qui n'est plus récupérée, est une
erreur aussi : l'inventaire suit le code.

    python3 scripts/tiers_compiles.py          # le dépôt courant, code 1 au premier écart
    python3 scripts/tiers_compiles.py --essai  # le contrôleur lui-même, sur un petit dossier
"""
import re
import sys
import tempfile
from pathlib import Path

# Relatifs à la racine : jamais ouverts (salle blanche des missions, copies de code de tiers).
EXCLUS = (
    ".git",
    "target",
    "node_modules",
    "patches",
    "docs/vbs.md",
    "docs/variante",
    "ref-caster",
    "cursor",
    "c_port/caster",
)
NOS_DEPOTS = ("github.com/rtk-community/",)
SECTION = "## Composants tiers compilés"
A_INVENTORIER = "### À inventorier"

URL = re.compile(r"https?://[^\s\"'<>()|`\\]+")
COMMIT = re.compile(r"(?<![0-9a-f])[0-9a-f]{40}(?![0-9a-f])")
ARG = re.compile(r"^\s*ARG\s+([A-Z0-9_]+?)_(REPO|COMMIT|REF|TAG|VERSION)=(\S+)", re.M)
GIT = re.compile(r"git\s+(?:-C\s+\S+\s+)?(?:clone|fetch)\b[^\n]*")


def normaliser(url):
    url = url.rstrip("/.,;:")
    if url.endswith(".git"):
        url = url[:-4]
    url = re.sub(r"^https?://(www\.)?", "", url)
    return url.lower()


def exclu(rel):
    return any(rel == e or rel.startswith(e + "/") for e in EXCLUS)


def fichiers_construction(racine):
    for p in sorted(racine.rglob("*")):
        rel = p.relative_to(racine).as_posix()
        if exclu(rel) or not p.is_file():
            continue
        nom = p.name
        if (nom == "Dockerfile" or nom.endswith(".Dockerfile") or nom.endswith(".sh")
                or nom == "Makefile" or nom.endswith(".mk")
                or (rel.startswith(".github/workflows/") and nom.endswith((".yml", ".yaml")))):
            yield p, rel


def recuperations(racine):
    """{adresse normalisée: {"commits": {commit: lieux}, "refs": set, "ou": lieux}},
    où les lieux sont des « fichier:ligne »."""
    trouve = {}

    def noter(url, fichier, ligne, commit=None, ref=None):
        cle = normaliser(url)
        if any(cle.startswith(d) for d in NOS_DEPOTS):
            return
        e = trouve.setdefault(cle, {"commits": {}, "refs": set(), "ou": set()})
        e["ou"].add(f"{fichier}:{ligne}")
        if commit:
            e["commits"].setdefault(commit, set()).add(f"{fichier}:{ligne}")
        if ref:
            e["refs"].add(ref)

    for p, rel in fichiers_construction(racine):
        texte = p.read_text(encoding="utf-8", errors="replace")
        args = {}
        for m in ARG.finditer(texte):
            ligne = texte.count("\n", 0, m.start()) + 1
            args.setdefault(m.group(1), {})[m.group(2)] = (m.group(3), ligne)
        for nom, a in args.items():
            if "REPO" not in a or not URL.match(a["REPO"][0]):
                continue
            url, ligne = a["REPO"]
            commit = a.get("COMMIT", (None,))[0]
            ref = next((a[k][0] for k in ("REF", "TAG", "VERSION") if k in a), None)
            noter(url, rel, ligne, commit if commit and COMMIT.fullmatch(commit) else None, ref)
        for m in GIT.finditer(texte):
            u = URL.search(m.group(0))
            if not u:
                continue
            ligne = texte.count("\n", 0, m.start()) + 1
            c = COMMIT.search(m.group(0)[u.end():])
            noter(u.group(0), rel, ligne, c.group(0) if c else None)
    return trouve


def inventaire(texte):
    """Lignes du tableau (adresse -> textes des lignes) et adresses de la liste « À inventorier »."""
    tableau, a_faire = {}, set()
    dans, sous = False, None
    for l in texte.splitlines():
        if l.startswith("## "):
            dans = l.strip() == SECTION
            sous = None
            continue
        if not dans:
            continue
        if l.startswith("### "):
            sous = l.strip()
            continue
        if sous is None and l.startswith("|"):
            for u in URL.findall(l):
                tableau.setdefault(normaliser(u), []).append(l)
        elif sous == A_INVENTORIER and l.lstrip().startswith("- "):
            for u in URL.findall(l):
                a_faire.add(normaliser(u))
    return tableau, a_faire


def controler(racine):
    tp = racine / "THIRD_PARTY.md"
    texte = tp.read_text(encoding="utf-8") if tp.is_file() else ""
    if SECTION not in texte:
        return [f"THIRD_PARTY.md : section « {SECTION[3:]} » absente"]
    tableau, a_faire = inventaire(texte)
    trouve = recuperations(racine)
    ecarts = []
    for url in sorted(trouve):
        e = trouve[url]
        ou = ", ".join(sorted(e["ou"]))
        if url in tableau and url in a_faire:
            ecarts.append(f"{url} : à la fois dans le tableau et « À inventorier »")
        elif url in tableau:
            lignes = " ".join(tableau[url])
            for c, lieux in sorted(e["commits"].items()):
                if c not in lignes:
                    ecarts.append(f"{url} : commit {c} ({', '.join(sorted(lieux))}) "
                                  "absent de sa ligne de THIRD_PARTY.md")
        elif url not in a_faire:
            ecarts.append(f"{url} : composant tiers compilé sans ligne dans THIRD_PARTY.md ({ou})")
    for url in sorted(tableau):
        employes = trouve.get(url, {}).get("commits", {})
        for c in sorted(set(COMMIT.findall(" ".join(tableau[url])))):
            if c not in employes:
                ecarts.append(f"{url} : commit {c} inscrit dans THIRD_PARTY.md mais plus récupéré")
        if url not in trouve:
            ecarts.append(f"{url} : ligne de THIRD_PARTY.md, mais plus récupéré nulle part")
    for url in sorted(a_faire - set(trouve)):
        ecarts.append(f"{url} : « À inventorier », mais plus récupéré nulle part")
    return ecarts


def essai():
    a = "1" * 40
    b = "2" * 40
    with tempfile.TemporaryDirectory() as tmp:
        r = Path(tmp)
        (r / "deploy").mkdir()
        (r / "deploy" / "x.Dockerfile").write_text(
            "FROM debian\nARG LIB_REPO=https://github.com/Exemple/Lib.git\n"
            f"ARG LIB_COMMIT={a}\nRUN git fetch \"$LIB_REPO\" \"$LIB_COMMIT\"\n"
            "RUN git clone https://github.com/rtk-community/rtkc-hub.git\n",
            encoding="utf-8")
        (r / "build.sh").write_text(
            f"git fetch --depth 1 https://github.com/exemple/lib.git {b}\n"
            "git clone --branch v1 https://example.org/autre.git\n", encoding="utf-8")
        (r / "patches").mkdir()
        (r / "patches" / "z.sh").write_text("git clone https://example.org/jamais-lu\n",
                                            encoding="utf-8")
        tp = r / "THIRD_PARTY.md"

        def attendu(texte, voulu, nom):
            tp.write_text(texte, encoding="utf-8")
            ecarts = controler(r)
            if ecarts != voulu:
                print(f"essai ({nom}) : résultat inattendu")
                for e in ecarts:
                    print(" ", e)
                return False
            return True

        cas = [
            ("# Tiers\n", [f"THIRD_PARTY.md : section « {SECTION[3:]} » absente"], "sans section"),
            (f"{SECTION}\n\n|x|\n|---|\n| https://github.com/exemple/lib | {a} |\n",
             ["example.org/autre : composant tiers compilé sans ligne dans THIRD_PARTY.md (build.sh:2)",
              f"github.com/exemple/lib : commit {b} (build.sh:1) absent de sa ligne de THIRD_PARTY.md"],
             "rouge"),
            (f"{SECTION}\n\n| https://github.com/exemple/lib | {a} ; {b} ; {'3' * 40} |\n\n"
             f"{A_INVENTORIER}\n\n- https://example.org/autre (build.sh)\n- https://example.org/vieux\n",
             [f"github.com/exemple/lib : commit {'3' * 40} inscrit dans THIRD_PARTY.md mais plus récupéré",
              "example.org/vieux : « À inventorier », mais plus récupéré nulle part"],
             "périmé"),
            (f"{SECTION}\n\n| <https://github.com/exemple/lib.git> | {a} ; {b} |\n\n"
             f"{A_INVENTORIER}\n\n- https://example.org/autre (build.sh)\n\n## Suite\n\n"
             "| https://example.org/hors-section |\n", [], "vert"),
        ]
        for texte, voulu, nom in cas:
            if not attendu(texte, voulu, nom):
                return 1
    print("essai : ok")
    return 0


def main():
    if "--essai" in sys.argv:
        return essai()
    racine = Path(__file__).resolve().parents[1]
    ecarts = controler(racine)
    if ecarts:
        print(f"{len(ecarts)} écart(s) entre les composants tiers compilés et THIRD_PARTY.md")
        for e in ecarts:
            print(e)
        return 1
    n = len(recuperations(racine))
    print(f"composants tiers compilés : {n}, tous dans THIRD_PARTY.md")
    return 0


if __name__ == "__main__":
    sys.exit(main())
