#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Numéros du hub et de la Station : relève (paquet de mises à jour) et contrôle.

Un fichier VERSION par produit, une seule ligne MAJEUR.MINEUR.CORRECTIF :
    hub      c/rtkc-hub/VERSION   (lu par c/rtkc-hub/Makefile : MH_VERSION)
    station  c_port/station/VERSION    (lu par c_port/station/station.mk : ST_VERSION)

Journal : un seul CHANGELOG.md. Les agents écrivent toujours sous « ## À venir ». Un paquet
(décision du propriétaire du 19/12/2026 : « regrouper en pack et modifier le numéro de la version
au passage ») renomme cette rubrique en
    ## Hub 1.0.1 · Station 1.0.3 — 2026-12-21
(seuls les produits relevés y figurent) et ouvre une nouvelle rubrique « À venir » vide au-dessus.
Le journal d'un produit est la suite des rubriques qui portent son nom
(tools/paquet/journal-publication.py).

    python3 -I tools/paquet/versions.py nouvelle hub 1.0.1 [station 1.0.3] [--date AAAA-MM-JJ] [--essai]
    python3 -I tools/paquet/versions.py controle [RÉFÉRENCE]     (CI : RÉFÉRENCE = main)
    python3 -I tools/paquet/versions.py lire hub|station
    python3 -I tools/paquet/versions.py --essai                  (essais de ce fichier)

Version définitive après des versions candidates : une candidate « X.Y.Z-rc.N » garde VERSION à X.Y.Z
(tools/version_publication.py). « nouvelle hub » accepte donc le numéro déjà en place, une seule fois,
quand l'étiquette d'une de ses candidates est dans cette copie du dépôt et qu'aucune rubrique ne porte
ce numéro ; VERSION ne change pas, « À venir » devient la rubrique de la version définitive. À lancer
en dernier, une fois la dernière candidate validée (cet outil ne sait pas si elle l'est) : ce qui
s'ajoute ensuite sous « À venir » est à déplacer à la main.

« controle » échoue (code 1) si un numéro n'est pas de la forme MAJEUR.MINEUR.CORRECTIF (nombres
sans zéro de tête), s'il recule par rapport à RÉFÉRENCE, ou s'il a monté sans rubrique
« ## … <Produit> X.Y.Z … » dans CHANGELOG.md.
"""
import datetime
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RACINE = Path(__file__).resolve().parents[2]
PRODUITS = {"hub": ("Hub", "c/rtkc-hub/VERSION"), "station": ("Station", "c_port/station/VERSION")}
NUMERO = re.compile(r"(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})")
A_VENIR = "## À venir"
# « ## Hub 1.0.1 · Station 1.0.3 — 2026-12-21 »
RUBRIQUE = re.compile(r"^## ((?:Hub|Station) [0-9.]+(?: · (?:Hub|Station) [0-9.]+)?) — ([0-9]{4}-[0-9]{2}-[0-9]{2})$")


class Refus(Exception):
    pass


def analyser(texte):
    """Tuple (MAJEUR, MINEUR, CORRECTIF) d'un numéro strict, ou None."""
    m = NUMERO.fullmatch(texte)
    return tuple(int(x) for x in m.groups()) if m else None


def lire_fichier(contenu, nom):
    """Numéro d'un fichier VERSION : une seule ligne, finie par un saut de ligne ou non."""
    lignes = contenu.split("\n")
    if lignes and lignes[-1] == "":
        lignes.pop()
    if len(lignes) != 1 or analyser(lignes[0]) is None:
        raise Refus(f"{nom} : « {contenu.strip()[:40]} » n'est pas de la forme MAJEUR.MINEUR.CORRECTIF "
                    "(trois nombres sans zéro de tête, une seule ligne)")
    return lignes[0]


def present(racine, produit):
    """Produit présent dans ce dépôt : son dossier existe (l'export public du hub n'a pas la Station)."""
    return (racine / PRODUITS[produit][1]).parent.is_dir()


def lire(racine, produit):
    nom = PRODUITS[produit][1]
    try:
        return lire_fichier((racine / nom).read_text(encoding="utf-8"), nom)
    except FileNotFoundError:
        raise Refus(f"{nom} absent") from None


def ecrire_atomique(chemin, texte):
    fd, tmp = tempfile.mkstemp(dir=chemin.parent, prefix="." + chemin.name + ".")
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as f:
            f.write(texte)
        os.chmod(tmp, 0o644)
        os.replace(tmp, chemin)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def renommer_a_venir(journal, entete):
    """Texte du CHANGELOG avec « ## À venir » renommée en `entete`, et une rubrique « À venir »
    vide ouverte au-dessus. Refus si la rubrique manque, est en double ou est vide."""
    lignes = journal.split("\n")
    pos = [i for i, l in enumerate(lignes) if l.rstrip() == A_VENIR]
    if len(pos) != 1:
        raise Refus(f"CHANGELOG.md : {len(pos)} rubrique(s) « {A_VENIR} » (une seule attendue)")
    i = pos[0]
    fin = next((k for k in range(i + 1, len(lignes)) if lignes[k].startswith("## ")), len(lignes))
    if not any(l.startswith("- ") for l in lignes[i + 1:fin]):
        raise Refus("CHANGELOG.md : la rubrique « À venir » est vide, rien à publier dans ce paquet")
    if any(l.rstrip() == entete for l in lignes):
        raise Refus(f"CHANGELOG.md : la rubrique « {entete} » existe déjà")
    return "\n".join(lignes[:i] + [A_VENIR, "", entete] + lignes[i + 1:])


def definitive_attendue(racine, journal, numero):
    """Hub : une candidate de ce numéro est étiquetée dans cette copie, et aucune rubrique ne le porte."""
    r = subprocess.run(["git", "-C", str(racine), "tag", "--list", f"v{numero}-rc.*"], capture_output=True, text=True)
    candidate = any(re.fullmatch(r"-rc\.[1-9][0-9]*", e[len(numero) + 1:]) for e in r.stdout.split("\n"))
    return candidate and all(nums.get("hub") != numero for _, nums, _, _ in rubriques(journal))


def nouvelle(racine, demandes, date, essai=False):
    """demandes : [(produit, numéro)]. Relève les VERSION et renomme la rubrique du journal."""
    if not demandes:
        raise Refus("usage : nouvelle hub X.Y.Z [station X.Y.Z]")
    vus = set()
    journal = racine / "CHANGELOG.md"
    texte = journal.read_text(encoding="utf-8")
    for produit, numero in demandes:
        if produit not in PRODUITS:
            raise Refus(f"produit inconnu : {produit} (hub ou station)")
        if produit in vus:
            raise Refus(f"{produit} donné deux fois")
        vus.add(produit)
        if analyser(numero) is None:
            raise Refus(f"{produit} : « {numero} » n'est pas de la forme MAJEUR.MINEUR.CORRECTIF")
        avant = lire(racine, produit)
        en_place = produit == "hub" and numero == avant
        if analyser(numero) <= analyser(avant) and not (en_place and definitive_attendue(racine, texte, numero)):
            raise Refus(f"{produit} : {numero} ne monte pas (numéro actuel : {avant})" + (
                f". Version définitive : il faut l'étiquette d'une de ses candidates, v{numero}-rc.N, dans cette copie "
                f"(git fetch --tags origin), et aucune rubrique « Hub {numero} » dans CHANGELOG.md" if en_place else ""))
    if not re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}", date):
        raise Refus(f"date « {date} » : AAAA-MM-JJ attendu")
    datetime.date.fromisoformat(date)
    ordre = sorted(demandes, key=lambda d: list(PRODUITS).index(d[0]))
    entete = "## " + " · ".join(f"{PRODUITS[p][0]} {n}" for p, n in ordre) + f" — {date}"
    nouveau = renommer_a_venir(texte, entete)
    if essai:
        return entete
    for produit, numero in ordre:
        ecrire_atomique(racine / PRODUITS[produit][1], numero + "\n")
    ecrire_atomique(journal, nouveau)
    return entete


def rubriques(journal):
    """[(entête, {produit: numéro}, date, lignes)] des rubriques de paquet du journal."""
    lignes = journal.split("\n")
    out = []
    for i, l in enumerate(lignes):
        m = RUBRIQUE.match(l.rstrip())
        if not m:
            continue
        nums = {}
        for part in m.group(1).split(" · "):
            nom, num = part.split(" ")
            nums[nom.lower()] = num
        fin = next((k for k in range(i + 1, len(lignes)) if lignes[k].startswith("## ")), len(lignes))
        out.append((l.rstrip(), nums, m.group(2), lignes[i + 1:fin]))
    return out


def git_show(racine, ref, chemin):
    r = subprocess.run(["git", "-C", str(racine), "show", f"{ref}:{chemin}"], capture_output=True, text=True)
    return r.stdout if r.returncode == 0 else None


def controle(racine, ref=None):
    """Liste des fautes (vide : bon)."""
    fautes = []
    journal = (racine / "CHANGELOG.md").read_text(encoding="utf-8")
    publiees = {}
    for entete, nums, _, _ in rubriques(journal):
        for p, n in nums.items():
            if analyser(n) is None:
                fautes.append(f"CHANGELOG.md : « {entete} » : {n} n'est pas de la forme MAJEUR.MINEUR.CORRECTIF")
            publiees.setdefault(p, set()).add(n)
    for produit, (nom, chemin) in PRODUITS.items():
        if not present(racine, produit):
            continue
        try:
            actuel = lire(racine, produit)
        except Refus as e:
            fautes.append(str(e))
            continue
        if ref is None:
            continue
        ancien_texte = git_show(racine, ref, chemin)
        if ancien_texte is None:
            continue  # fichier nouveau dans cette branche
        try:
            ancien = lire_fichier(ancien_texte, f"{chemin} de {ref}")
        except Refus:
            continue  # numéro de référence illisible : seul l'actuel est contrôlé
        if analyser(actuel) < analyser(ancien):
            fautes.append(f"{chemin} : {actuel} recule (référence {ref} : {ancien})")
        elif analyser(actuel) > analyser(ancien) and actuel not in publiees.get(produit, set()):
            fautes.append(f"{chemin} : {actuel} sans rubrique « ## … {nom} {actuel} — date » dans CHANGELOG.md "
                          "(tools/paquet/nouvelle-version.sh)")
    return fautes


# ---------------------------------------------------------------------------------------- essais

def _essais():
    import shutil
    ok = 0

    def verifie(cond, quoi):
        nonlocal ok
        if not cond:
            raise AssertionError(quoi)
        ok += 1

    d = Path(tempfile.mkdtemp(prefix="versions-essai-"))
    try:
        for p in PRODUITS.values():
            (d / p[1]).parent.mkdir(parents=True, exist_ok=True)
            (d / p[1]).write_text("0.1.0\n")
        (d / "CHANGELOG.md").write_text("# Journal\n\n## À venir\n- Hub C, une chose.\n- Station C, une autre.\n\n## Ancien\n- x\n")
        subprocess.run(["git", "init", "-q", str(d)], check=True)
        env = dict(os.environ, GIT_AUTHOR_NAME="e", GIT_AUTHOR_EMAIL="e@e", GIT_COMMITTER_NAME="e", GIT_COMMITTER_EMAIL="e@e")
        subprocess.run(["git", "-C", str(d), "add", "-A"], check=True)
        subprocess.run(["git", "-C", str(d), "commit", "-qm", "base"], check=True, env=env)
        # Forme des numéros.
        for bon in ("0.1.0", "1.0.0", "10.20.30"):
            verifie(analyser(bon) is not None, f"{bon} refusé")
        for mauvais in ("1.0", "1.0.0.0", "01.0.0", "1.00.0", "v1.0.0", "1.0.0-rc1", "1.0.0 ", "", "1..0", "a.b.c"):
            verifie(analyser(mauvais) is None, f"{mauvais} accepté")
        verifie(controle(d, "HEAD") == [], "état de départ refusé")
        # Numéro mal formé.
        (d / PRODUITS["hub"][1]).write_text("1.0\n")
        verifie(any("MAJEUR" in f for f in controle(d, "HEAD")), "1.0 non signalé")
        (d / PRODUITS["hub"][1]).write_text("0.1.0\n0.2.0\n")
        verifie(any("MAJEUR" in f for f in controle(d, "HEAD")), "deux lignes non signalées")
        # Recul.
        (d / PRODUITS["hub"][1]).write_text("0.0.9\n")
        verifie(any("recule" in f for f in controle(d, "HEAD")), "recul non signalé")
        # Montée à la main, sans rubrique du journal.
        (d / PRODUITS["hub"][1]).write_text("0.2.0\n")
        verifie(any("sans rubrique" in f for f in controle(d, "HEAD")), "montée sans journal non signalée")
        (d / PRODUITS["hub"][1]).write_text("0.1.0\n")
        # Relève refusée : numéro qui ne monte pas, produit inconnu, mauvaise forme.
        for dem, motif in (([("hub", "0.1.0")], "ne monte pas"), ([("hub", "0.0.1")], "ne monte pas"),
                           ([("rover", "1.0.0")], "inconnu"), ([("hub", "1.0")], "MAJEUR"),
                           ([("hub", "1.0.0"), ("hub", "1.0.1")], "deux fois")):
            try:
                nouvelle(d, dem, "2026-12-21")
                verifie(False, f"{dem} accepté")
            except Refus as e:
                verifie(motif in str(e), f"{dem} : {e}")
        verifie((d / PRODUITS["hub"][1]).read_text() == "0.1.0\n", "VERSION changé malgré le refus")
        # Essai à blanc : rien n'est écrit.
        avant = (d / "CHANGELOG.md").read_text()
        e = nouvelle(d, [("station", "1.0.0"), ("hub", "1.0.0")], "2026-12-21", essai=True)
        verifie(e == "## Hub 1.0.0 · Station 1.0.0 — 2026-12-21", e)
        verifie((d / "CHANGELOG.md").read_text() == avant, "essai à blanc écrit")
        # Relève du paquet : deux produits.
        nouvelle(d, [("station", "1.0.0"), ("hub", "1.0.0")], "2026-12-21")
        verifie((d / PRODUITS["hub"][1]).read_text() == "1.0.0\n", "hub non relevé")
        verifie((d / PRODUITS["station"][1]).read_text() == "1.0.0\n", "station non relevée")
        j = (d / "CHANGELOG.md").read_text()
        verifie(j.startswith("# Journal\n\n## À venir\n\n## Hub 1.0.0 · Station 1.0.0 — 2026-12-21\n- Hub C, une chose."), j[:120])
        verifie(controle(d, "HEAD") == [], f"paquet refusé : {controle(d, 'HEAD')}")
        r = rubriques(j)
        verifie(len(r) == 1 and r[0][1] == {"hub": "1.0.0", "station": "1.0.0"} and r[0][2] == "2026-12-21", str(r))
        # Rubrique « À venir » vide : rien à publier.
        try:
            nouvelle(d, [("hub", "1.0.1")], "2026-12-22")
            verifie(False, "paquet vide accepté")
        except Refus as e:
            verifie("vide" in str(e), str(e))
        # Paquet d'un seul produit.
        (d / "CHANGELOG.md").write_text(j.replace("## À venir\n", "## À venir\n- Hub C, correctif.\n", 1))
        nouvelle(d, [("hub", "1.0.1")], "2026-12-22")
        j = (d / "CHANGELOG.md").read_text()
        verifie("## À venir\n\n## Hub 1.0.1 — 2026-12-22\n- Hub C, correctif.\n" in j, j[:200])
        verifie((d / PRODUITS["station"][1]).read_text() == "1.0.0\n", "station relevée sans demande")
        verifie(controle(d, "HEAD") == [], str(controle(d, "HEAD")))
        # Version définitive après des candidates étiquetées : le numéro en place est accepté une fois.
        sys.path.insert(0, str(RACINE / "tools"))
        sys.dont_write_bytecode = True
        import version_publication as vp
        (d / PRODUITS["hub"][1]).write_text("1.1.0\n")
        base = "# Journal\n\n## À venir\n- Hub C, une chose.{}\n\n## Hub 1.0.1 — 2026-12-22\n- x\n"

        def etiqueter(nom):
            subprocess.run(["git", "-C", str(d), "tag", nom], check=True, env=env)

        def refusee(journal, numero, motif, quoi, produit="hub"):
            (d / "CHANGELOG.md").write_text(journal)
            try:
                nouvelle(d, [(produit, numero)], "2026-12-23")
                verifie(False, quoi)
            except Refus as e:
                verifie(motif in str(e) and (d / "CHANGELOG.md").read_text() == journal, f"{quoi} : {e}")
        refusee(base.format(""), "1.1.0", "ne monte pas", "numéro en place accepté sans candidate")
        cite = base.format(" Version candidate `1.1.0-rc.1`, avant `1.1.0`.")
        refusee(cite, "1.1.0", "git fetch --tags", "numéro en place accepté pour une candidate citée, sans étiquette")
        for autre in ("1.1.0-rc1", "1.1.0-rc.0", "11.1.0-rc.1", "1.1.0-rc.1-essai", "1.0.1-rc.1", "1.1.01-rc.1"):
            etiqueter(f"v{autre}")
            refusee(base.format(f" Voir {autre}."), "1.1.0", "ne monte pas", f"numéro en place accepté pour {autre}")
        etiqueter("v1.1.0-rc.1")
        etiqueter("v1.0.0-rc.1")
        refusee(base.format(" Hub 1.0.0-rc.1."), "1.0.0", "ne monte pas", "Station acceptée pour une candidate du hub", "station")
        refusee(cite, "1.0.1", "ne monte pas", "numéro dépassé accepté")
        refusee(cite.replace("- Hub C, une chose.", "Hub C, une chose."), "1.1.0", "vide", "« À venir » vide accepté")
        (d / "CHANGELOG.md").write_text(cite)
        (d / "docs/notes-de-version").mkdir(parents=True)
        (d / "docs/notes-de-version/1.1.0.md").write_text("# Notes\n")
        try:
            vp.decider(d, "refs/tags/v1.1.0", "1.1.0")
            verifie(False, "étiquette définitive acceptée sans rubrique du journal")
        except vp.Refus as e:
            verifie("pas de rubrique" in str(e), str(e))
        verifie(nouvelle(d, [("hub", "1.1.0")], "2026-12-23") == "## Hub 1.1.0 — 2026-12-23", "rubrique de la définitive")
        j = (d / "CHANGELOG.md").read_text()
        verifie("## À venir\n\n## Hub 1.1.0 — 2026-12-23\n- Hub C, une chose." in j, j[:200])
        verifie((d / PRODUITS["hub"][1]).read_text() == "1.1.0\n", "VERSION changé par la définitive")
        verifie(vp.decider(d, "refs/tags/v1.1.0", "1.1.0") == ("v1.1.0", "1.1.0", False, True), "étiquette définitive refusée")
        refusee(j.replace("## À venir\n", "## À venir\n- Hub C, une suite.\n", 1), "1.1.0", "ne monte pas",
                "version définitive publiée deux fois")
        # Produit absent de ce dépôt (export du hub, sans la Station) : non contrôlé.
        import shutil as _sh
        _sh.rmtree(d / "c_port")
        verifie(controle(d, "HEAD") == [], f"Station absente : {controle(d, 'HEAD')}")
        # Le dépôt lui-même.
        verifie(controle(RACINE) == [], f"dépôt : {controle(RACINE)}")
    finally:
        shutil.rmtree(d)
    print(f"versions.py : {ok} vérifications, toutes bonnes")


def main(argv):
    if argv[1:] == ["--essai"]:
        _essais()
        return 0
    if len(argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    cmd, args = argv[1], argv[2:]
    try:
        if cmd == "lire" and len(args) == 1 and args[0] in PRODUITS:
            print(lire(RACINE, args[0]))
            return 0
        if cmd == "controle" and len(args) <= 1:
            fautes = controle(RACINE, args[0] if args else None)
            for f in fautes:
                print(f"ÉCHEC : {f}", file=sys.stderr)
            if not fautes:
                print("numéros : " + ", ".join(f"{p} {lire(RACINE, p)}" for p in PRODUITS if present(RACINE, p)) + " — bons")
            return 1 if fautes else 0
        if cmd == "nouvelle":
            essai = "--essai" in args
            args = [a for a in args if a != "--essai"]
            date = datetime.date.today().isoformat()
            if "--date" in args:
                k = args.index("--date")
                if k + 1 >= len(args):
                    raise Refus("--date AAAA-MM-JJ")
                date = args[k + 1]
                del args[k:k + 2]
            if len(args) % 2:
                raise Refus("usage : nouvelle hub X.Y.Z [station X.Y.Z] [--date AAAA-MM-JJ] [--essai]")
            entete = nouvelle(RACINE, list(zip(args[0::2], args[1::2])), date, essai)
            if essai:
                print(f"(essai à blanc, rien n'est écrit) rubrique : {entete}")
            else:
                print(f"Paquet relevé. Rubrique du journal : {entete}")
                print("Ensuite : relire CHANGELOG.md, commit, puis journal-publication.py pour les notes et le canal.")
            return 0
    except Refus as e:
        print(f"REFUS : {e}", file=sys.stderr)
        return 1
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
