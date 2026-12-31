#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Version d'une publication du hub, d'après la référence Git qui lance le flux
(.github/workflows/publication.yml, tâche « version » ; marche à suivre : docs/publication.md).

    python3 -I tools/version_publication.py refs/tags/v1.0.0-rc.1   # une étiquette : contrôles complets
    python3 -I tools/version_publication.py refs/heads/main        # autre chose : essai à blanc
    python3 -I tools/version_publication.py refs/tags/v1.0.0 --numero-main 1.0.0
    python3 -I tools/version_publication.py refs/tags/v1.0.0-rc.2 --etiquettes etiquettes.txt
    python3 -I tools/version_publication.py --essai                # essais de ce script

Règles :

- le numéro du hub reste c/rtkc-hub/VERSION (MAJEUR.MINEUR.CORRECTIF, sans suffixe) ;
- une étiquette de publication s'écrit « vX.Y.Z » (version définitive) ou « vX.Y.Z-rc.N » (version
  candidate, N entier à partir de 1, sans zéro devant) ; X.Y.Z doit être le numéro de VERSION.
  C'est la seule forme d'étiquette ;
- la version publiée est l'étiquette sans son « v » : « 1.0.0-rc.1 » nomme l'archive
  (rtkc-hub-1.0.0-rc.1.tar.gz), les notes et la version GitHub. L'ordre des versions est celui de
  SemVer : 1.0.0-rc.1 < 1.0.0-rc.2 < … < 1.0.0-rc.9 < 1.0.0-rc.10 < 1.0.0. Le point compte :
  SemVer compare comme un nombre un identifiant fait de chiffres (« 10 » après « 9 »), mais comme
  un texte « rc10 », qu'il classerait avant « rc2 ». La forme collée « rcN » est donc refusée ;
- les notes docs/notes-de-version/<version>.md doivent exister, et CHANGELOG.md doit citer la
  version. Pour une version définitive, une simple mention ne suffit pas : le journal doit avoir sa
  rubrique « ## Hub X.Y.Z — date », écrite par tools/paquet/nouvelle-version.sh ;
- avec --numero-main : refus si le numéro de l'étiquette est antérieur à celui de la branche main
  (on ne publie pas, après coup, une version d'un numéro déjà dépassé) ;
- avec --etiquettes <fichier> (la sortie de « git ls-remote --tags origin », les étiquettes du
  dépôt) : refus d'une version candidate « vX.Y.Z-rc.N » quand l'étiquette définitive « vX.Y.Z »
  existe déjà (on ne publie pas une candidate d'une version déjà sortie) ;
- toute autre référence (branche, lancement à la main hors étiquette) donne un essai à blanc :
  archive « X.Y.Z-essai », rien n'est créé sur GitHub.

Écrit quatre lignes « clé=valeur » (etiquette, version, candidate, publier), au format des sorties
d'une tâche GitHub. Code 1 et un message sur la sortie d'erreur si une règle n'est pas tenue.
"""
import re
import sys
import tempfile
from pathlib import Path

# « [0-9] » et non « \d » : « \d » accepte aussi les chiffres d'autres écritures (Unicode).
ETIQUETTE = re.compile(r"v((?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*))(-rc\.[1-9][0-9]*)?")
NUMERO = re.compile(r"(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)")
# Fin d'une rubrique du journal, après « ## Hub X.Y.Z » (forme écrite par tools/paquet/versions.py).
RESTE_RUBRIQUE = r"(?: · Station [0-9.]+)? — [0-9]{4}-[0-9]{2}-[0-9]{2}[ \t]*$"
LIGNE_ETIQUETTE = re.compile(r"[0-9a-f]{40,64}\trefs/tags/([^\s^]+)(\^\{\})?")
PREFIXE = "refs/tags/"
FICHIER = "c/rtkc-hub/VERSION"


class Refus(Exception):
    pass


def numero(racine):
    try:
        n = (racine / FICHIER).read_text(encoding="utf-8").strip()
    except OSError as e:
        raise Refus(f"{FICHIER} illisible : {e}") from e
    if not NUMERO.fullmatch(n):
        raise Refus(f"{FICHIER} invalide : « {n} » (MAJEUR.MINEUR.CORRECTIF attendu)")
    return n


def rang(n):
    return tuple(int(x) for x in n.split("."))


def etiquettes_du_depot(texte):
    """Noms des étiquettes d'une sortie de « git ls-remote --tags » ; toute autre ligne est un refus."""
    noms = set()
    for ligne in texte.split("\n"):
        if not ligne:
            continue
        m = LIGNE_ETIQUETTE.fullmatch(ligne)
        if not m:
            raise Refus(f"liste des étiquettes illisible : ligne « {ligne[:80]} »")
        noms.add(m.group(1))
    return noms


def decider(racine, ref, numero_main=None, etiquettes=None):
    """Rend (etiquette, version, candidate, publier) ou lève Refus."""
    n = numero(racine)
    if numero_main is not None and not NUMERO.fullmatch(numero_main):
        raise Refus(f"numéro de main invalide : « {numero_main} » (MAJEUR.MINEUR.CORRECTIF attendu)")
    if not ref.startswith(PREFIXE):
        return "", f"{n}-essai", False, False
    etiquette = ref[len(PREFIXE):]
    m = ETIQUETTE.fullmatch(etiquette)
    if not m:
        raise Refus(f"étiquette « {etiquette} » refusée : « vX.Y.Z » ou « vX.Y.Z-rc.N » (N à partir de 1) attendu")
    if m.group(1) != n:
        raise Refus(f"étiquette « {etiquette} » : {FICHIER} vaut {n}, pas {m.group(1)} "
                    "(relever VERSION par une modification relue, voir docs/publication.md)")
    if numero_main is not None and rang(n) < rang(numero_main):
        raise Refus(f"étiquette « {etiquette} » : version antérieure à celle de la branche main ({numero_main}) ; "
                    "on ne publie pas un numéro déjà dépassé")
    if etiquettes is not None and m.group(2) is not None and f"v{n}" in etiquettes:
        raise Refus(f"étiquette « {etiquette} » : la version définitive v{n} existe déjà ; "
                    "on ne publie pas une version candidate d'une version déjà sortie")
    version = etiquette[1:]
    notes = racine / "docs/notes-de-version" / f"{version}.md"
    if not notes.is_file() or not notes.read_text(encoding="utf-8").strip():
        raise Refus(f"notes de version absentes ou vides : docs/notes-de-version/{version}.md")
    try:
        journal = (racine / "CHANGELOG.md").read_text(encoding="utf-8")
    except OSError as e:
        raise Refus(f"CHANGELOG.md illisible : {e}") from e
    if not re.search(r"(?<![\w.-])" + re.escape(version) + r"(?![\w.-])", journal):
        raise Refus(f"CHANGELOG.md ne cite pas la version {version}")
    if m.group(2) is None and not re.search(r"^## Hub " + re.escape(version) + RESTE_RUBRIQUE, journal, re.M):
        raise Refus(f"CHANGELOG.md n'a pas de rubrique « ## Hub {version} — AAAA-MM-JJ » : "
                    f"l'écrire avec tools/paquet/nouvelle-version.sh hub {version} (docs/publication.md, paragraphe 4)")
    return etiquette, version, m.group(2) is not None, True


def essai():
    """Chaque règle sur un faux dépôt : ce qui doit passer passe, chaque faute est refusée."""
    fautes, vus = 0, 0
    rubrique = "## Hub 1.0.0 — 2026-12-22\n"

    def depot(tmp, numero_="1.0.0", notes=("1.0.0-rc.1", "1.0.0"), journal="## 1.0.0-rc.1\n\n" + rubrique):
        r = Path(tmp)
        (r / FICHIER).parent.mkdir(parents=True)
        (r / FICHIER).write_text(numero_ + "\n", encoding="utf-8")
        (r / "docs/notes-de-version").mkdir(parents=True)
        for v in notes:
            (r / "docs/notes-de-version" / f"{v}.md").write_text("# Notes\n", encoding="utf-8")
        (r / "CHANGELOG.md").write_text(journal, encoding="utf-8")
        return r

    essai_blanc = ("", "1.0.0-essai", False, False)
    bons = {
        "refs/tags/v1.0.0-rc.1": ("v1.0.0-rc.1", "1.0.0-rc.1", True, True),
        "refs/tags/v1.0.0-rc.9": ("v1.0.0-rc.9", "1.0.0-rc.9", True, True),
        "refs/tags/v1.0.0-rc.10": ("v1.0.0-rc.10", "1.0.0-rc.10", True, True),
        "refs/tags/v1.0.0": ("v1.0.0", "1.0.0", False, True),
        "refs/heads/main": essai_blanc,
        "refs/heads/v1.0.0-rc.1": essai_blanc,
        "refs/heads/hub-v1.0.0": essai_blanc,
        "refs/pull/3/merge": essai_blanc,
    }
    toutes = ("1.0.0-rc.1", "1.0.0-rc.9", "1.0.0-rc.10", "1.0.0")
    tout_cite = "".join(f"## {v}\n\n" for v in toutes[:-1]) + rubrique
    for ref, attendu in bons.items():
        for numero_main in (None, "1.0.0", "0.9.9"):
            vus += 1
            with tempfile.TemporaryDirectory() as tmp:
                try:
                    vu = decider(depot(tmp, notes=toutes, journal=tout_cite), ref, numero_main)
                except Refus as e:
                    vu = f"refus : {e}"
                if vu != attendu:
                    print(f"essai {ref} (main {numero_main}) : attendu {attendu}, obtenu {vu}")
                    fautes += 1
    # Formes refusées même quand les notes et le journal les citent : seule la forme compte.
    cite = {"notes": ("1.0.0-rc1", "1.0.0-rc10", "1.0.0-rc.0", "1.0.0-rc.01", "1.0.0-rc.1.1", "1.0.0"),
            "journal": "## 1.0.0-rc1\n\n## 1.0.0-rc10\n\n## 1.0.0-rc.0\n\n## 1.0.0-rc.01\n\n## 1.0.0-rc.1.1\n\n## 1.0.0\n"}
    refus = {
        "autre numéro": ("refs/tags/v1.0.1-rc.1", {}, None, "vaut 1.0.0"),
        "autre préfixe": ("refs/tags/hub-v1.0.0", {}, None, "refusée"),
        "autre préfixe, candidate": ("refs/tags/hub-v1.0.0-rc.1", {}, None, "refusée"),
        "V majuscule": ("refs/tags/V1.0.0", {}, None, "refusée"),
        "sans v": ("refs/tags/1.0.0", {}, None, "refusée"),
        "rc collé (rc1)": ("refs/tags/v1.0.0-rc1", cite, None, "refusée"),
        "rc collé (rc10)": ("refs/tags/v1.0.0-rc10", cite, None, "refusée"),
        "rc.0": ("refs/tags/v1.0.0-rc.0", cite, None, "refusée"),
        "rc.01": ("refs/tags/v1.0.0-rc.01", cite, None, "refusée"),
        "rc.1.1": ("refs/tags/v1.0.0-rc.1.1", cite, None, "refusée"),
        "rc sans numéro": ("refs/tags/v1.0.0-rc", {}, None, "refusée"),
        "rc. sans numéro": ("refs/tags/v1.0.0-rc.", {}, None, "refusée"),
        "RC majuscule": ("refs/tags/v1.0.0-RC.1", {}, None, "refusée"),
        "autre suffixe": ("refs/tags/v1.0.0-beta.1", {}, None, "refusée"),
        "suite": ("refs/tags/v1.0.0-rc.1 ; echo", {}, None, "refusée"),
        "ligne en plus": ("refs/tags/v1.0.0\n", {}, None, "refusée"),
        "deux nombres": ("refs/tags/v1.0", {}, None, "refusée"),
        "zéro devant": ("refs/tags/v01.0.0", {}, None, "refusée"),
        "étiquette vide": ("refs/tags/", {}, None, "refusée"),
        "notes absentes": ("refs/tags/v1.0.0-rc.1", {"notes": ("1.0.0",)}, None, "notes de version absentes"),
        "journal muet": ("refs/tags/v1.0.0-rc.1", {"journal": "## 1.0.0-rc.10\n\n## 1.0.0\n"}, None, "ne cite pas"),
        "journal qui ne cite que « 1.0 »": ("refs/tags/v1.0.0", {"journal": "## 1.0 — première publication\n"}, None, "ne cite pas"),
        "définitive citée dans une ligne, sans rubrique": ("refs/tags/v1.0.0", {"journal": "## À venir\n- La version 1.0.0 suit ses candidates.\n"}, None, "pas de rubrique"),
        "définitive, rubrique sans date": ("refs/tags/v1.0.0", {"journal": "## Hub 1.0.0\n"}, None, "pas de rubrique"),
        "définitive, rubrique d'un autre produit": ("refs/tags/v1.0.0", {"journal": "## Station 1.0.0 — 2026-12-22\n"}, None, "pas de rubrique"),
        "définitive, rubrique citée dans une ligne": ("refs/tags/v1.0.0", {"journal": "- Voir " + rubrique}, None, "pas de rubrique"),
        "définitive, rubrique d'un numéro voisin": ("refs/tags/v1.0.0", {"journal": "## Hub 1.0.01 — 2026-12-22\n- Après 1.0.0 seulement.\n"}, None, "pas de rubrique"),
        "VERSION candidate": ("refs/tags/v1.0.0-rc.1", {"numero_": "1.0.0-rc.1"}, None, "invalide"),
        "VERSION vide": ("refs/heads/main", {"numero_": ""}, None, "invalide"),
        "version antérieure à main (correctif)": ("refs/tags/v1.0.0", {}, "1.0.1", "antérieure"),
        "version antérieure à main (mineur)": ("refs/tags/v1.0.0-rc.2", {"notes": ("1.0.0-rc.2",), "journal": "1.0.0-rc.2\n"}, "1.1.0", "antérieure"),
        "version antérieure à main (9 avant 10)": ("refs/tags/v1.9.0", {"numero_": "1.9.0", "notes": ("1.9.0",), "journal": "1.9.0\n"}, "1.10.0", "antérieure"),
        "numéro de main mal formé": ("refs/tags/v1.0.0", {}, "1.0", "numéro de main invalide"),
        "numéro de main mal formé, essai à blanc": ("refs/heads/main", {}, "v1.0.0", "numéro de main invalide"),
        "chiffre d'une autre écriture (candidate)": ("refs/tags/v1.0.0-rc.1\u0662", {"notes": ("1.0.0-rc.1\u0662",), "journal": "1.0.0-rc.1\u0662\n"}, None, "refusée"),
        "chiffre d'une autre écriture (numéro)": ("refs/tags/v1.0.\u0660", {}, None, "refusée"),
        "VERSION avec un chiffre d'une autre écriture": ("refs/heads/main", {"numero_": "1.0.1\u0662"}, None, "invalide"),
        "numéro de main avec un chiffre d'une autre écriture": ("refs/tags/v1.0.0", {}, "1.0.\u0661", "numéro de main invalide"),
    }
    for nom, (ref, reglages, numero_main, attendu) in refus.items():
        vus += 1
        with tempfile.TemporaryDirectory() as tmp:
            try:
                vu = decider(depot(tmp, **reglages), ref, numero_main)
            except Refus as e:
                if attendu in str(e):
                    continue
                vu = f"autre refus : {e}"
            print(f"essai {nom} : refus « {attendu} » attendu, obtenu {vu}")
            fautes += 1
    # Un numéro de main égal ou plus ancien ne gêne pas (10 vient après 9) ; rubrique du hub seul, ou des deux produits.
    for numero_main, deux in (("1.9.0", ""), ("1.10.0", " · Station 1.0.3")):
        vus += 1
        with tempfile.TemporaryDirectory() as tmp:
            try:
                decider(depot(tmp, numero_="1.10.0", notes=("1.10.0",), journal=f"## Hub 1.10.0{deux} — 2026-12-22\n"), "refs/tags/v1.10.0", numero_main)
            except Refus as e:
                print(f"essai 1.10.0 contre main {numero_main} : accepté attendu, obtenu refus : {e}")
                fautes += 1
    # Étiquettes du dépôt : une candidate est refusée quand la version définitive existe déjà.
    h = "0123456789abcdef0123456789abcdef01234567"
    sorties = f"{h}\trefs/tags/v1.0.0-rc.1\n{h}\trefs/tags/v1.0.0\n{h}\trefs/tags/v1.0.0^{{}}\n"
    avant = f"{h}\trefs/tags/v1.0.0-rc.1\n{h}\trefs/tags/v0.9.0\n{h}\trefs/tags/v1.0.00\n{h}\trefs/tags/hub-v1.0.0\n"
    for nom, ref, liste, attendu in (
            ("candidate après la définitive", "refs/tags/v1.0.0-rc.3", sorties, "existe déjà"),
            ("candidate déjà posée, après la définitive", "refs/tags/v1.0.0-rc.1", sorties, "existe déjà"),
            ("définitive relancée", "refs/tags/v1.0.0", sorties, None),
            ("candidate avant la définitive", "refs/tags/v1.0.0-rc.9", avant, None),
            ("aucune étiquette", "refs/tags/v1.0.0-rc.1", "", None),
            ("essai à blanc", "refs/heads/main", sorties, None),
            ("liste illisible", "refs/tags/v1.0.0-rc.1", "fatal: erreur\n", "illisible"),
            ("liste illisible (nom avec espace)", "refs/tags/v1.0.0-rc.1", f"{h}\trefs/tags/v1.0.0 x\n", "illisible"),
            ("liste illisible (branche)", "refs/tags/v1.0.0-rc.1", f"{h}\trefs/heads/main\n", "illisible")):
        vus += 1
        with tempfile.TemporaryDirectory() as tmp:
            try:
                decider(depot(tmp, notes=toutes, journal=tout_cite), ref, None,
                        etiquettes_du_depot(liste))
                vu = None
            except Refus as e:
                vu = str(e)
        if (vu is None) != (attendu is None) or (attendu is not None and attendu not in vu):
            print(f"essai {nom} : attendu {attendu!r}, obtenu {vu!r}")
            fautes += 1
    print(f"essai de version_publication : {vus} cas, " + ("ok" if not fautes else f"{fautes} cas faux"))
    return 0 if not fautes else 1


def main():
    args = sys.argv[1:]
    if args == ["--essai"]:
        return essai()
    numero_main, liste = None, None
    reste = args[1:]
    while len(reste) >= 2 and reste[0] in ("--numero-main", "--etiquettes"):
        if reste[0] == "--numero-main" and numero_main is None:
            numero_main = reste[1]
        elif reste[0] == "--etiquettes" and liste is None:
            liste = reste[1]
        else:
            break
        reste = reste[2:]
    if not args or reste or args[0].startswith("--"):
        print("usage : version_publication.py <référence Git> [--numero-main X.Y.Z] [--etiquettes <fichier>] | --essai",
              file=sys.stderr)
        return 2
    try:
        etiquettes = None
        if liste is not None:
            try:
                etiquettes = etiquettes_du_depot(Path(liste).read_text(encoding="utf-8"))
            except (OSError, ValueError) as e:
                raise Refus(f"liste des étiquettes illisible : {e}") from e
        etiquette, version, candidate, publier = decider(Path(__file__).resolve().parents[1], args[0], numero_main, etiquettes)
    except Refus as e:
        print(f"REFUS : {e}", file=sys.stderr)
        return 1
    print(f"etiquette={etiquette}")
    print(f"version={version}")
    print(f"candidate={'true' if candidate else 'false'}")
    print(f"publier={'true' if publier else 'false'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
