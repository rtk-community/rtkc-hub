#!/usr/bin/env python3
"""Liens relatifs et ancres des documents .md et .html.

Ne lit pas les dossiers interdits (caster, variante, vbs, cursor).
N'écrit que docs/audit/liens.md. Ne corrige aucun lien.

    python3 -I scripts/audit-liens.py
"""
import os
import re
import sys
import unicodedata
from pathlib import Path

DEPOT = Path(__file__).resolve().parents[1]
SORTIE = DEPOT / "docs" / "audit" / "liens.md"

# Chemins jamais lus. c_port/caster est exclu en entier, y compris banc/.
EXCLUS = (
    "c_port/caster/",
    "docs/variante/",
    "cursor/",
    "ref-caster/",
    "patches/vbsd",
)
FICHIERS_EXCLUS = {
    "docs/vbs.md",
}
DOSSIERS_IGNORES = {".git", "target", "node_modules", "dist", "build"}

LIEN_MD = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)(?:\s+[^)]*)?\)")
DEF_MD = re.compile(r"^\s{0,3}\[[^\]]+\]:\s*(\S+)")
HREF = re.compile(r"""(?:href|src)\s*=\s*["']([^"']+)["']""", re.I)
TITRE = re.compile(r"^(#{1,6})\s+(.+?)\s*#*\s*$")
ID_HTML = re.compile(r"""\b(?:id|name)\s*=\s*["']([^"']+)["']""", re.I)
BALISE = re.compile(r"<[^>]+>")
CODE_INLINE = re.compile(r"`[^`\n]*`")


def exclu(rel):
    rel = rel.replace("\\", "/")
    if rel in FICHIERS_EXCLUS:
        return True
    return any(rel.startswith(p) or ("/" + p) in ("/" + rel) for p in EXCLUS)


def dans_code(ligne, debut):
    avant = ligne[:debut]
    return avant.count("`") % 2 == 1


def slug(texte):
    texte = BALISE.sub("", texte)
    texte = re.sub(r"!\[([^\]]*)\]\([^)]*\)", r"\1", texte)
    texte = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", texte)
    texte = texte.replace("`", "")
    texte = re.sub(r"[*_~]", "", texte)
    texte = unicodedata.normalize("NFC", texte).strip().lower()
    garde = []
    for car in texte:
        if car in " -_":
            garde.append(car)
            continue
        cat = unicodedata.category(car)
        if cat[0] in "LMN" or cat == "Pc":
            garde.append(car)
    texte = "".join(garde)
    texte = re.sub(r"\s+", "-", texte).strip("-")
    return texte


def ancres_de(chemin, texte):
    vues = {}
    ancres = set()
    if chemin.suffix.lower() == ".md":
        dans_bloc = False
        for ligne in texte.splitlines():
            if ligne.strip().startswith("```"):
                dans_bloc = not dans_bloc
                continue
            if dans_bloc:
                continue
            m = TITRE.match(ligne)
            if not m:
                for ident in ID_HTML.findall(ligne):
                    ancres.add(ident)
                continue
            base = slug(m.group(2))
            if not base:
                continue
            n = vues.get(base, 0)
            vues[base] = n + 1
            ancres.add(base if n == 0 else f"{base}-{n}")
    for ident in ID_HTML.findall(texte):
        ancres.add(ident)
    return ancres


def liens_de(chemin, texte):
    trouves = []
    dans_bloc = False
    md = chemin.suffix.lower() == ".md"
    for numero, ligne in enumerate(texte.splitlines(), 1):
        if ligne.strip().startswith("```"):
            dans_bloc = not dans_bloc
            continue
        if dans_bloc:
            continue
        motifs = (LIEN_MD, DEF_MD, HREF) if md else (HREF,)
        for motif in motifs:
            for m in motif.finditer(ligne):
                if dans_code(ligne, m.start()):
                    continue
                trouves.append((numero, m.group(1).strip()))
    return trouves


def externe(url):
    bas = url.lower()
    return bas.startswith(("http://", "https://", "mailto:", "tel:", "data:", "javascript:", "//"))


def resoudre(depuis, url):
    chemin, _, ancre = url.partition("#")
    chemin = chemin.split("?", 1)[0]
    ancre = ancre.split("?", 1)[0]
    if not chemin:
        return depuis, ancre, True
    if chemin.startswith("/"):
        return None, ancre, False
    cible = (depuis.parent / chemin).resolve()
    try:
        cible.relative_to(DEPOT)
    except ValueError:
        return cible, ancre, True
    return cible, ancre, True


def existe(cible):
    if cible.is_file():
        return cible
    if cible.is_dir():
        for nom in ("README.md", "index.html", "index.md"):
            if (cible / nom).is_file():
                return cible / nom
        return cible
    if cible.suffix == "":
        for suf in (".md", ".html"):
            if cible.with_suffix(suf).is_file():
                return cible.with_suffix(suf)
    return None


def cellule(texte):
    return str(texte).replace("|", "\\|").replace("\n", " ")


def main():
    ecarts = []
    cache_ancres = {}
    for racine, dossiers, fichiers in os.walk(DEPOT):
        dossiers[:] = [d for d in dossiers if d not in DOSSIERS_IGNORES]
        rel_racine = Path(racine).resolve().relative_to(DEPOT).as_posix()
        if rel_racine == ".":
            rel_racine = ""
        if exclu(rel_racine + "/" if rel_racine else ""):
            dossiers[:] = []
            continue
        for nom in fichiers:
            if not nom.endswith((".md", ".html")):
                continue
            chemin = Path(racine) / nom
            rel = chemin.resolve().relative_to(DEPOT).as_posix()
            if exclu(rel):
                continue
            try:
                texte = chemin.read_text(encoding="utf-8", errors="replace")
            except OSError as exc:
                ecarts.append((rel, 0, "", f"lecture impossible ({exc.strerror})"))
                continue
            cache_ancres[chemin.resolve()] = ancres_de(chemin, texte)
            for numero, url in liens_de(chemin, texte):
                if not url or externe(url):
                    continue
                # Route de l'application (#/bases, #reglages/station) ou gabarit (${id}).
                fragment = url[1:] if url.startswith("#") else url.partition("#")[2]
                if fragment and ("/" in fragment or "$" in fragment or "{" in fragment):
                    if url.startswith("#"):
                        continue
                cible, ancre, relatif = resoudre(chemin.resolve(), url)
                if not relatif:
                    continue
                if cible is None:
                    continue
                fichier = existe(cible)
                if fichier is None:
                    ecarts.append((rel, numero, url, "fichier introuvable"))
                    continue
                if not ancre or not fichier.is_file():
                    continue
                if fichier.resolve() not in cache_ancres and fichier.suffix.lower() in {".md", ".html"}:
                    try:
                        cache_ancres[fichier.resolve()] = ancres_de(fichier, fichier.read_text(encoding="utf-8", errors="replace"))
                    except OSError:
                        cache_ancres[fichier.resolve()] = set()
                if ancre not in cache_ancres.get(fichier.resolve(), set()):
                    ecarts.append((rel, numero, url, "ancre introuvable"))
    ecarts.sort(key=lambda e: (e[0], e[1], e[2]))
    lignes = [
        "# Liens qui ne mènent nulle part",
        "",
        "Lecture des fichiers `.md` et `.html`. Les adresses externes ne sont pas appelées.",
        "Les blocs de code ne sont pas lus comme des liens. Rien n'a été corrigé par ce passage.",
        "",
        "| fichier | ligne | lien | raison |",
        "| --- | --- | --- | --- |",
    ]
    if not ecarts:
        lignes.append("| — | — | — | aucun lien relatif cassé |")
    else:
        for rel, numero, url, raison in ecarts:
            lignes.append("| " + " | ".join(cellule(x) for x in (rel, numero, url, raison)) + " |")
    lignes.append("")
    lignes.append(f"{len(ecarts)} lien(s).")
    lignes.append("")
    SORTIE.parent.mkdir(parents=True, exist_ok=True)
    SORTIE.write_text("\n".join(lignes), encoding="utf-8")
    print(f"{len(ecarts)} liens, écrit {SORTIE.relative_to(DEPOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
