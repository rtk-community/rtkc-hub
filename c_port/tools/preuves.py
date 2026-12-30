# SPDX-License-Identifier: AGPL-3.0-or-later
"""Conserver les entrées seules et contrôler toutes les colonnes, sans tolérance."""
import argparse
import gzip
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gel_sommes

CORPUS = {"corpus": "test_parity", "corpus-engine": "test_engine", "corpus-vrs": "test_vrs"}


def verifier(nom, fichier):
    racine = Path("gel") if nom == "corpus" else Path("gel/public")
    blocs = []
    sommes = gel_sommes.sommes(fichier, blocs)
    for cle, lignes in (("sommes", sommes), ("blocs", blocs)):
        attendu = gel_sommes.lire(racine / f"{nom}.{cle}.tsv")
        if attendu != lignes:
            # La ligne * couvre aussi l'ordre des cas entre fonctions et les octets finaux.
            rang = next((i for i, (a, b) in enumerate(zip(attendu, lignes)) if a != b),
                        min(len(attendu), len(lignes)))
            raise SystemExit(f"ÉCART {nom}.{cle} ligne {rang + 1} "
                             f"attendu {attendu[rang:rang+1]}, obtenu {lignes[rang:rang+1]}")
    print(nom, "identique", sommes[-1], flush=True)


def preparer(source, archive):
    archive.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=archive.parent) as tmp:
        cible = Path(tmp) / archive.name
        with source.open("rb") as flux, gzip.GzipFile(cible, "wb", mtime=0) as sortie:
            for ligne in flux:
                fonction, entree, _ = ligne.split(b"\t", 2)
                sortie.write(fonction + b"\t" + entree + b"\t\n")
        cible.replace(archive)


def rejouer(nom, programme, archive, tmp):
    entrees = tmp / "entrees"
    sorties = tmp / "sorties"
    env = {k: v for k, v in os.environ.items() if not k.startswith(("GC_GEL_", "GC_HARNESS_"))}
    if nom == "corpus":
        subprocess.run([programme, os.devnull], check=True,
                       env=dict(env, GC_GEL_GENERER=str(entrees)))
    else:
        if not archive.is_file():
            raise SystemExit(f"{archive} absent. Fournir GEL_ENTREES ou lancer make preparer-preuves.")
        with gzip.open(archive, "rb") as source, entrees.open("wb") as cible:
            shutil.copyfileobj(source, cible)
    subprocess.run([programme, "-q", entrees], check=True,
                   env=dict(env, GC_HARNESS_SORTIES=str(sorties)))
    verifier(nom, sorties)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["preparer", "verifier", "codec"])
    parser.add_argument("build", type=Path)
    parser.add_argument("entrees", type=Path)
    args = parser.parse_args()
    if args.action == "preparer":
        for nom in CORPUS:
            verifier(nom, args.build / f"{nom}.txt")
    Path("build").mkdir(exist_ok=True)  # fr_grille relit build/c-grille.tmp
    for nom, programme in CORPUS.items():
        archive = args.entrees / f"{nom}.entrees.gz"
        if args.action == "preparer":
            if nom != "corpus":
                preparer(args.build / f"{nom}.txt", archive)
        elif nom == "corpus" or args.action != "codec":
            with tempfile.TemporaryDirectory(dir=args.build) as tmp:
                rejouer(nom, (args.build / programme).resolve(), archive, Path(tmp))


if __name__ == "__main__":
    main()
