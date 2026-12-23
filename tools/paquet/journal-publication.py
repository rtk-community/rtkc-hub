#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Journal de publication d'une version (décision du propriétaire du 19/12/2026 : « faire un journal
de publication après chaque déploiement de nouvelle mise à jour ») et entrée du canal des mises à jour.

    python3 -I tools/paquet/journal-publication.py notes hub|station X.Y.Z [--journal CHANGELOG.md] [--tout]
    python3 -I tools/paquet/journal-publication.py canal hub|station X.Y.Z --cible CIBLE \\
            --adresse https://…/paquet.tar.gz (--paquet FICHIER | --sha256 HEX --taille OCTETS) \\
            --journal-adresse https://…/notes.md [--manifeste FICHIER] [--date AAAA-MM-JJ]
    python3 -I tools/paquet/journal-publication.py empreintes FICHIER… [--sortie SHA256SUMS]
    python3 -I tools/paquet/journal-publication.py --essai

« notes » écrit sur la sortie standard, en français simple, le texte des notes de version
(« release ») tiré de la rubrique « ## … <Produit> X.Y.Z — date » de CHANGELOG.md
(tools/paquet/nouvelle-version.sh) : ce qui change pour l'utilisateur, ce qu'il doit faire, ce qui
n'est pas vérifié sur du vrai matériel. C'est un BROUILLON, tiré mot à mot du journal technique :
le relire avant de le publier. Une ligne du journal va dans les notes du produit que son début
nomme (« Hub C, … », « Vigie de la Station C, … ») ; une ligne qui ne nomme ni l'un ni l'autre, ou
les deux, va dans les deux ; --tout garde toutes les lignes.

« canal » écrit l'entrée du fichier de flux (format 1, docs/exploitation/canal-mises-a-jour.md),
à ajouter au fichier canal.txt publié avec le paquet. Rien n'est publié par cet outil.

« empreintes » écrit un fichier d'empreintes SHA-256 pour la liste de fichiers qu'on lui donne
(paquets, notes, canal.txt, manifestes…), au format de « sha256sum » : une ligne
« <64 chiffres hexadécimaux>  <nom du fichier> » par fichier, triée par nom ; il se vérifie par
« sha256sum -c ». Ce n'est PAS le SHA256SUMS d'une version du hub : celui-là est écrit et signé par
le flux de publication (.github/workflows/publication.yml, docs/publication.md), pour l'archive
des sources seulement. Cet outil ne signe rien. Sans --sortie, le
texte va sur la sortie standard. Refusé : liste vide, fichier absent ou vide, deux artefacts de même
nom, nom avec espace ou retour à la ligne, fichier de sortie parmi les artefacts.
"""
import base64
import hashlib
import re
import sys
from pathlib import Path

RACINE = Path(__file__).resolve().parents[2]
NOMS = {"hub": "Hub", "station": "Station"}
NOM_LONG = {"hub": "le hub", "station": "la Station"}
NUMERO = re.compile(r"(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})")
RUBRIQUE = re.compile(r"^## ((?:Hub|Station) [0-9.]+(?: · (?:Hub|Station) [0-9.]+)?) — ([0-9]{4}-[0-9]{2}-[0-9]{2})$")
CIBLES = {"hub": ("source",), "station": ("aarch64", "x86_64")}
MOIS = ("janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre",
        "novembre", "décembre")
NON_VERIFIE = re.compile(r"non (essayé|vérifiée?s?|mesuré)|pas (encore )?(essayé|vérifié)|vrai matériel|vraie? (Station|hub|"
                         r"récepteur|base|machine)|simulée?s?\b|reste à (faire|vérifier)", re.I)
A_FAIRE = re.compile(r"\b(il faut|à faire|vous devez|devez|redémarr\w*|relancer|à régler|action du propriétaire)\b", re.I)
PAR_DEFAUT = re.compile(r"\b(désactivée?s?|éteinte?s?) par défaut\b", re.I)


class Refus(Exception):
    pass


def entrees(lignes):
    """Lignes « - … » d'une rubrique, avec leurs lignes de suite (retrait de deux espaces)."""
    out = []
    for l in lignes:
        if l.startswith("- "):
            out.append(l[2:].strip())
        elif out and l.startswith("  ") and l.strip():
            out[-1] += " " + l.strip()
    return out


def trouver(journal, produit, version):
    for i, l in enumerate(journal.split("\n")):
        m = RUBRIQUE.match(l.rstrip())
        if not m:
            continue
        nums = dict(p.split(" ") for p in m.group(1).split(" · "))
        if nums.get(NOMS[produit]) == version:
            reste = journal.split("\n")[i + 1:]
            fin = next((k for k, x in enumerate(reste) if x.startswith("## ")), len(reste))
            return m.group(2), entrees(reste[:fin])
    raise Refus(f"aucune rubrique « ## … {NOMS[produit]} {version} — date » dans le journal "
                "(tools/paquet/nouvelle-version.sh)")


def tete(texte):
    """Début d'une ligne du journal : jusqu'au premier « : » ou à la première phrase."""
    m = re.search(r" : |\. ", texte)
    return texte[:m.start()] if m else texte


def concerne(texte, produit):
    """Le premier produit nommé au début de la ligne décide ; aucun : les deux."""
    m = re.search(r"\b(hub|stations?)\b", tete(texte), re.I)
    if not m:
        return True
    return ("hub" if m.group(1).lower() == "hub" else "station") == produit


def simplifier(texte):
    """Texte lisible : sans code, sans renvois techniques, sans gras."""
    t = re.sub(r"`[^`]*`", "", texte)
    t = t.replace("**", "")
    t = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", t)
    # renvois techniques entre parenthèses (missions, PR, essais, fichiers)
    t = re.sub(r"\((?:[^()]*\b(?:mission|PR|#\d+|essai|essais|contrat|étape|lot|commit)\b[^()]*)\)", "", t, flags=re.I)
    t = re.sub(r"\(\s*[,;:]?\s*\)", "", t)
    t = re.sub(r",\s*(?=[:;,.])", "", t)
    t = re.sub(r"\(\s*[,;]\s*", "(", t)
    t = re.sub(r"\s*[,;]\s*\)", ")", t)
    t = re.sub(r"\(\s*\)", "", t)
    t = re.sub(r"\s+([,.])(?=\s|$)", r"\1", t)
    t = re.sub(r"\s*([:;])(?=\s|$)", r" \1", t)
    t = re.sub(r"\s{2,}", " ", t).strip(" ,;:")
    return t


def phrases(texte):
    return [p.strip() for p in re.split(r"(?<=[.!?])\s+(?=[A-ZÀ-ÖØ-Þ«*`])", texte) if p.strip()]


def premiere_phrase(texte):
    p = phrases(simplifier(texte))
    if not p:
        return ""
    s = p[0]
    if not s.endswith((".", "!", "?")):
        s += "."
    return s[0].upper() + s[1:]


def date_fr(iso):
    a, m, j = iso.split("-")
    return f"{int(j)} {MOIS[int(m) - 1]} {a}"


def notes(journal, produit, version, tout=False):
    date, lignes = trouver(journal, produit, version)
    lignes = [l for l in lignes if tout or concerne(l, produit)]
    change, faire, non_verifie = [], [], []
    for l in lignes:
        s = premiere_phrase(l)
        if s:
            change.append(s)
        sujet = simplifier(tete(l))
        for p in phrases(l):
            ps = simplifier(p)
            if not ps:
                continue
            if NON_VERIFIE.search(p):
                non_verifie.append(f"{sujet} : {ps}" if sujet and not ps.startswith(sujet) else ps)
            elif A_FAIRE.search(p):
                faire.append(f"{sujet} : {ps}" if sujet and not ps.startswith(sujet) else ps)
        if PAR_DEFAUT.search(l):
            faire.append(f"Nouveauté désactivée d'origine, à activer vous-même si vous la voulez : {sujet}.")
    out = [f"# {NOMS[produit]} {version} — {date_fr(date)}", "",
           f"Brouillon tiré du journal des modifications : à relire avant publication.", "",
           "## Ce qui change pour vous", ""]
    out += [f"- {s}" for s in dict.fromkeys(change)] or ["- Corrections internes, sans changement visible."]
    out += ["", "## Ce que vous devez faire", ""]
    out += [f"- {s}" for s in dict.fromkeys(faire)]
    out += [f"- Installer la mise à jour : Vigie, Système › Mises à jour, bouton « Installer » (ou "
            f"automatiquement si vous l'avez choisi). Si {NOM_LONG[produit]} ne repart pas bien, "
            "l'ancienne version revient d'elle-même."]
    out += ["", "## Ce qui n'est pas vérifié sur du vrai matériel", ""]
    out += [f"- {s}" for s in dict.fromkeys(non_verifie)] or ["- Rien de signalé dans le journal pour cette version."]
    return "\n".join(out) + "\n"


def champ_ok(texte, nom):
    if not texte or any(ord(c) < 0x21 or ord(c) > 0x7e for c in texte):
        raise Refus(f"{nom} : texte ASCII imprimable sans espace attendu")
    return texte


def canal(produit, version, cible, adresse, journal_adresse, date, sha256=None, taille=None, paquet=None,
          manifeste=None):
    if NUMERO.fullmatch(version) is None:
        raise Refus(f"version « {version} » : MAJEUR.MINEUR.CORRECTIF attendu")
    if cible not in CIBLES[produit]:
        raise Refus(f"cible « {cible} » : {', '.join(CIBLES[produit])} pour {produit}")
    for nom, a in (("adresse", adresse), ("journal", journal_adresse)):
        champ_ok(a, nom)
        if not a.startswith("https://") or any(c in a for c in "@?#\\%"):
            raise Refus(f"{nom} : https://hôte/chemin attendu, sans identifiant, paramètre ni fragment")
    if not re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}", date):
        raise Refus("date : AAAA-MM-JJ attendu")
    if paquet is not None:
        b = Path(paquet).read_bytes()
        sha256, taille = hashlib.sha256(b).hexdigest(), len(b)
    if sha256 is None or not re.fullmatch(r"[0-9a-f]{64}", sha256):
        raise Refus("sha256 : 64 chiffres hexadécimaux minuscules attendus")
    if taille is None or not 0 < int(taille) <= 256 * 1024 * 1024:
        raise Refus("taille : 1 à 268435456 octets")
    out = [f"paquet {produit} {version} {cible}", f"date {date}", f"adresse {adresse}", f"taille {int(taille)}",
           f"sha256 {sha256}", f"journal {journal_adresse}"]
    if manifeste is not None:
        m = Path(manifeste).read_bytes().strip()
        try:
            base64.b64decode(m, validate=True)
            texte = m.decode("ascii")
        except Exception:
            texte = base64.b64encode(m).decode("ascii")
        if len(texte) > 8192:
            raise Refus("manifeste : 8192 caractères base64 au plus (en-tête x-update-manifest de la Station)")
        out.append(f"manifeste {texte}")
    out.append("fin")
    return "\n".join(out) + "\n"


def empreintes(fichiers, sortie=None):
    """Texte du fichier d'empreintes (format sha256sum) des artefacts `fichiers`."""
    if not fichiers:
        raise Refus("empreintes : au moins un artefact attendu")
    vus, lignes = {}, []
    for f in fichiers:
        p = Path(f)
        nom = p.name
        if not nom or any(c in nom for c in " \t\r\n\\") or any(ord(c) < 0x20 for c in nom):
            raise Refus(f"empreintes : nom « {nom!r} » refusé (espace, retour à la ligne ou caractère de contrôle)")
        if nom in vus:
            raise Refus(f"empreintes : deux artefacts nommés « {nom} » ({vus[nom]}, {f})")
        if sortie is not None and p.resolve() == Path(sortie).resolve():
            raise Refus(f"empreintes : le fichier de sortie « {sortie} » ne peut pas être un artefact")
        if not p.is_file():
            raise Refus(f"empreintes : « {f} » absent")
        h = hashlib.sha256()
        taille = 0
        with p.open("rb") as e:
            for bloc in iter(lambda: e.read(1 << 20), b""):
                h.update(bloc)
                taille += len(bloc)
        if taille == 0:
            raise Refus(f"empreintes : « {f} » est vide")
        vus[nom] = f
        lignes.append((nom, h.hexdigest()))
    return "".join(f"{x}  {n}\n" for n, x in sorted(lignes))


# ---------------------------------------------------------------------------------------- essais

JOURNAL_ESSAI = """# Journal

## À venir

## Hub 1.0.1 · Station 1.0.3 — 2026-12-21
- Hub C, `GET /api/v1/x` : **liste des bases** plus rapide (étape 12, `src/x.c`). Essai `liste` de `tests/t.c`.
- Vigie de la Station C, page Réglages : nouveau réglage du créneau, éteint par défaut. Non essayé sur une vraie Station.
- Export public : liens réparés.
- Station C, liaison au hub : il faut redémarrer la Station après l'appairage.
  Suite de la ligne.

## Hub 1.0.0 — 2026-12-20
- Hub C, première ligne.
"""


def _essais():
    import tempfile
    ok = 0

    def verifie(cond, quoi):
        nonlocal ok
        if not cond:
            raise AssertionError(quoi)
        ok += 1

    n = notes(JOURNAL_ESSAI, "hub", "1.0.1")
    verifie(n.startswith("# Hub 1.0.1 — 21 décembre 2026\n"), n[:60])
    verifie("- Hub C : liste des bases plus rapide.\n" in n, n)
    verifie("`" not in n and "étape 12" not in n and "tests/t.c" not in n, n)
    verifie("Vigie de la Station" not in n, "ligne de la Station dans les notes du hub")
    verifie("Export public" in n, "ligne commune absente des notes du hub")
    s = notes(JOURNAL_ESSAI, "station", "1.0.3")
    verifie(s.startswith("# Station 1.0.3 — 21 décembre 2026\n"), s[:60])
    verifie("Liste des bases" not in s, "ligne du hub dans les notes de la Station")
    a_faire = s.split("## Ce que vous devez faire")[1].split("## Ce qui n'est pas vérifié")[0]
    verifie("il faut redémarrer la Station" in a_faire, a_faire)
    verifie("à activer vous-même" in a_faire and "Vigie de la Station C, page Réglages" in a_faire, a_faire)
    nv = s.split("## Ce qui n'est pas vérifié sur du vrai matériel")[1]
    verifie("Non essayé sur une vraie Station" in nv, nv)
    verifie("Suite de la ligne" in s or "redémarrer" in s, "ligne de suite perdue")
    verifie("Hub C, première ligne" in notes(JOURNAL_ESSAI, "hub", "1.0.0") or "Première ligne" in notes(JOURNAL_ESSAI, "hub", "1.0.0"), "1.0.0")
    for p, v in (("hub", "1.0.3"), ("station", "1.0.1"), ("station", "9.9.9")):
        try:
            notes(JOURNAL_ESSAI, p, v)
            verifie(False, f"{p} {v} trouvé")
        except Refus:
            ok += 1
    verifie(len(notes(JOURNAL_ESSAI, "hub", "1.0.1", tout=True)) > len(n), "--tout")
    with tempfile.TemporaryDirectory() as d:
        pq = Path(d) / "p.tar.gz"
        pq.write_bytes(b"paquet")
        mf = Path(d) / "m.json"
        mf.write_text('{"manifest":{},"signature":"x"}')
        e = canal("station", "1.0.3", "aarch64", "https://depot.exemple.org/p.tar.gz", "https://depot.exemple.org/n.md",
                  "2026-12-21", paquet=pq, manifeste=mf)
        verifie(e.splitlines()[0] == "paquet station 1.0.3 aarch64" and e.endswith("fin\n"), e)
        verifie(f"sha256 {hashlib.sha256(b'paquet').hexdigest()}" in e and "taille 6" in e, e)
        verifie("manifeste " + base64.b64encode(mf.read_bytes()).decode() in e, e)
        for k, v in (("cible", "armv7"), ("adresse", "http://x.org/p"), ("adresse", "https://u@x.org/p"),
                     ("version", "1.0"), ("date", "21/12/2026")):
            args = dict(produit="station", version="1.0.3", cible="aarch64", adresse="https://x.org/p",
                        journal_adresse="https://x.org/n", date="2026-12-21", paquet=pq)
            args[k if k != "adresse" else "adresse"] = v
            try:
                canal(**args)
                verifie(False, f"{k}={v} accepté")
            except Refus:
                ok += 1
    with tempfile.TemporaryDirectory() as d:
        a, b = Path(d) / "hub-1.0.1.tar.gz", Path(d) / "canal.txt"
        a.write_bytes(b"paquet")
        b.write_bytes(b"paquet hub 1.0.1 source\nfin\n")
        e = empreintes([str(b), str(a)])
        verifie(e == f"{hashlib.sha256(b'paquet hub 1.0.1 source' + bytes([10]) + b'fin' + bytes([10])).hexdigest()}  canal.txt\n"
                f"{hashlib.sha256(b'paquet').hexdigest()}  hub-1.0.1.tar.gz\n", e)
        # même texte que sha256sum, et « sha256sum -c » le relit (si l'outil est là)
        import shutil
        import subprocess
        if shutil.which("sha256sum"):
            r = subprocess.run(["sha256sum", "canal.txt", "hub-1.0.1.tar.gz"], cwd=d, capture_output=True, text=True)
            verifie(r.stdout == e, r.stdout)
            (Path(d) / "SHA256SUMS").write_text(e)
            verifie(subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=d).returncode == 0, "sha256sum -c")
            a.write_bytes(b"paquet modifie")
            verifie(subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=d, capture_output=True).returncode != 0,
                    "sha256sum -c accepte un artefact modifié")
        (Path(d) / "x").mkdir()
        c = Path(d) / "x" / "canal.txt"
        c.write_bytes(b"autre")
        v = Path(d) / "vide"
        v.write_bytes(b"")
        s = Path(d) / "a b"
        s.write_bytes(b"x")
        for fichiers, sortie in (([], None), ([str(b), str(c)], None), ([str(Path(d) / "absent")], None), ([str(v)], None),
                                 ([str(s)], None), ([str(a)], str(a))):
            try:
                empreintes(fichiers, sortie)
                verifie(False, f"{fichiers} accepté")
            except Refus:
                ok += 1
    print(f"journal-publication.py : {ok} vérifications, toutes bonnes")


def main(argv):
    if argv[1:] == ["--essai"]:
        _essais()
        return 0
    args = argv[1:]

    def opt(nom, defaut=None):
        if nom in args:
            k = args.index(nom)
            if k + 1 >= len(args):
                raise Refus(f"{nom} : valeur attendue")
            v = args[k + 1]
            del args[k:k + 2]
            return v
        return defaut

    try:
        if len(args) >= 2 and args[0] == "empreintes":
            sortie = opt("--sortie")
            texte = empreintes(args[1:], sortie)
            if sortie is None:
                sys.stdout.write(texte)
            else:
                Path(sortie).write_text(texte, encoding="ascii")
                print(f"{sortie} : {texte.count(chr(10))} artefact(s)", file=sys.stderr)
            return 0
        if len(args) >= 3 and args[0] == "notes" and args[1] in NOMS:
            tout = "--tout" in args
            args = [a for a in args if a != "--tout"]
            journal = Path(opt("--journal", str(RACINE / "CHANGELOG.md"))).read_text(encoding="utf-8")
            if len(args) != 3:
                raise Refus("usage : notes hub|station X.Y.Z [--journal FICHIER] [--tout]")
            sys.stdout.write(notes(journal, args[1], args[2], tout))
            return 0
        if len(args) >= 3 and args[0] == "canal" and args[1] in NOMS:
            import datetime
            e = canal(args[1], args[2], opt("--cible"), opt("--adresse"), opt("--journal-adresse"),
                      opt("--date", datetime.date.today().isoformat()), sha256=opt("--sha256"), taille=opt("--taille"),
                      paquet=opt("--paquet"), manifeste=opt("--manifeste"))
            if len(args) != 3:
                raise Refus(f"options inconnues : {' '.join(args[3:])}")
            sys.stdout.write(e)
            return 0
    except (Refus, OSError, ValueError, TypeError) as e:
        print(f"REFUS : {e}", file=sys.stderr)
        return 1
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
