#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Liens internes de README.md, README.en.md et de docs/ : le fichier existe, l'ancre aussi.

Un lien interne est un chemin du dépôt (relatif au fichier, ou depuis la racine s'il
commence par /). Les adresses http, mailto et les ancres seules d'une page web externe
ne sont pas des liens internes. Les blocs de code ne comptent pas.

Les fichiers que la mission interdit de lire ne sont pas ouverts : on vérifie seulement
qu'ils existent.

    python3 scripts/liens.py          # le dépôt courant, code 1 si un lien est mort
    python3 scripts/liens.py --essai  # le contrôleur lui-même, sur un petit dossier
"""
import re
import sys
import tempfile
from pathlib import Path

# Relatifs à la racine. On ne lit pas leur texte (mission : salle blanche).
EXCLUS = (
    "docs/variante",
    "docs/vbs.md",
    "patches",
    "ref-caster",
    "cursor",
    "c_port/caster",
)
BANC_CASTER = "c_port/caster/banc"

LIEN = re.compile(r"!?\[[^\[\]]*\]\(([^)\s]+)(?:\s+[^)]*)?\)")
DEF = re.compile(r"(?m)^[ ]{0,3}\[([^\]]+)\]:[ \t]*(\S+)")
HTML = re.compile(r"""(?:href|src)\s*=\s*["']([^"']+)["']""", re.I)
TITRE = re.compile(r"(?m)^(#{1,6})[ \t]+(.+?)[ \t]*$")
ANCRE = re.compile(r"""(?:id|name)\s*=\s*["']([^"']+)["']""", re.I)
FENCE = re.compile(r"(?ms)^(`{3,}|~{3,}).*?\n\1[ \t]*$")


def exclu(rel):
    """Vrai si le chemin ne doit pas être ouvert."""
    p = rel.replace("\\", "/")
    if p == "c_port/caster" or p.startswith("c_port/caster/"):
        return not (p == BANC_CASTER or p.startswith(BANC_CASTER + "/"))
    for e in EXCLUS:
        if e == "c_port/caster":
            continue
        if p == e or p.startswith(e + "/"):
            return True
    return False


def ancre_de(titre):
    """Ancre GitHub d'un titre : minuscules, ponctuation retirée, espaces en tirets."""
    titre = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", titre)
    titre = re.sub(r"`([^`]*)`", r"\1", titre)
    titre = re.sub(r"<[^>]+>", "", titre)
    titre = titre.lower()
    chars = []
    for ch in titre:
        if ch.isalnum() or ch in " _-":
            chars.append(ch)
        elif ch.isspace():
            chars.append(" ")
    s = re.sub(r"[ \t_]+", "-", "".join(chars)).strip("-")
    return s


def ancres(texte):
    vues = {}
    out = set(ANCRE.findall(texte))
    for m in TITRE.finditer(texte):
        base = ancre_de(m.group(2))
        if not base:
            continue
        n = vues.get(base, 0)
        vues[base] = n + 1
        out.add(base if n == 0 else f"{base}-{n}")
    return out


def sans_code(texte):
    return FENCE.sub("", texte)


def cibles(texte):
    brut = sans_code(texte)
    out = [m.group(1) for m in LIEN.finditer(brut)]
    out += [m.group(2) for m in DEF.finditer(brut)]
    out += HTML.findall(brut)
    return out


def interne(url):
    u = url.strip().strip("<>")
    if not u or u.startswith("#"):
        return u if u.startswith("#") else None
    bas = u.split("?", 1)[0]
    if re.match(r"^[a-z][a-z0-9+.-]*:", bas, re.I):
        return None
    return u


def resoudre(src, url, racine):
    chemin, _, ancre = url.partition("#")
    chemin = chemin.split("?", 1)[0]
    if not chemin:
        return src, ancre or None
    if chemin.startswith("/"):
        dest = (racine / chemin[1:]).resolve()
    else:
        dest = (src.parent / chemin).resolve()
    return dest, ancre or None


def controler(racine, fichiers):
    morts = []
    for src in fichiers:
        try:
            texte = src.read_text(encoding="utf-8")
        except OSError as e:
            morts.append(f"{src}: illisible ({e})")
            continue
        ici = ancres(texte)
        for url in cibles(texte):
            u = interne(url)
            if u is None:
                continue
            if u.startswith("#"):
                if u[1:] not in ici:
                    morts.append(f"{src.relative_to(racine)} : ancre {u} absente")
                continue
            dest, ancre = resoudre(src, u, racine)
            try:
                rel = dest.relative_to(racine).as_posix()
            except ValueError:
                morts.append(f"{src.relative_to(racine)} : {url} sort du dépôt")
                continue
            if not dest.exists():
                morts.append(f"{src.relative_to(racine)} : {url} introuvable")
                continue
            if ancre and dest.is_file() and not exclu(rel):
                if dest.suffix.lower() in {".md", ".markdown"}:
                    if ancre not in ancres(dest.read_text(encoding="utf-8", errors="replace")):
                        morts.append(f"{src.relative_to(racine)} : {url} ancre absente")
    return morts


def fichiers_doc(racine):
    docs = [racine / "README.md", racine / "README.en.md"]
    docs += sorted((racine / "docs").rglob("*.md"))
    return [p for p in docs if p.is_file() and not exclu(p.relative_to(racine).as_posix())]


def essai():
    with tempfile.TemporaryDirectory() as tmp:
        racine = Path(tmp)
        (racine / "docs").mkdir()
        (racine / "README.md").write_text(
            "# Accueil\n\nVoir [le guide](docs/guide.md#poser).\n\n[manquant](docs/absent.md)\n",
            encoding="utf-8",
        )
        (racine / "docs" / "guide.md").write_text(
            "# Guide\n\n## Poser\n\nRetour [accueil](../README.md#accueil).\n",
            encoding="utf-8",
        )
        (racine / "README.en.md").write_text(
            "# Home\n\nSee [the guide](docs/guide.md#poser).\n\n[missing](docs/missing.md)\n",
            encoding="utf-8",
        )
        morts = controler(racine, fichiers_doc(racine))
        if morts != ["README.md : docs/absent.md introuvable", "README.en.md : docs/missing.md introuvable"]:
            print("essai : résultat inattendu")
            for m in morts:
                print(" ", m)
            return 1
        (racine / "docs" / "guide.md").write_text("# Guide\n\n## Poser\n\nTexte.\n", encoding="utf-8")
        (racine / "README.md").write_text("Voir [ok](docs/guide.md#poser).\n", encoding="utf-8")
        (racine / "README.en.md").write_text("See [ok](docs/guide.md#poser).\n", encoding="utf-8")
        if controler(racine, fichiers_doc(racine)):
            print("essai : un lien valide a été refusé")
            return 1
    print("essai : ok")
    return 0


def main():
    if "--essai" in sys.argv:
        return essai()
    racine = Path(__file__).resolve().parents[1]
    morts = controler(racine, fichiers_doc(racine))
    if morts:
        print(f"{len(morts)} lien(s) mort(s)")
        for m in morts:
            print(m)
        return 1
    n = len(fichiers_doc(racine))
    print(f"liens internes : {n} fichiers, 0 mort")
    return 0


if __name__ == "__main__":
    sys.exit(main())
