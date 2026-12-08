# -*- coding: utf-8 -*-
"""Compare deux répétitions du temps réel, époque par époque.

Usage : python bench/vrs/repetition/comparer.py DOSSIER_A DOSSIER_B

Sert à vérifier qu'un passage coupé puis repris donne le même résultat qu'un passage sans
coupure. Les temps mesurés (délais, attente, calcul) et le nombre de rovers connectés à un
instant donné changent d'un passage à l'autre : ils ne sont pas comparés. Tout le reste l'est :
état de chaque époque du rover, écarts au point connu, satellites, ratio, décision du service,
bases présentes, satellites fermés, et les comptes de bilan.json.

Code de sortie : 0 si tout est identique, 1 sinon.
"""
import csv
import json
import os
import sys

# Colonnes ignorées, par journal.
LIBRES = {
    "mobile.csv": ("delai_s",),
    "mobile-tuile.csv": ("delai_s",),
    "reseau.csv": ("attente_ms", "calcul_ms", "delai_s", "abonnes", "servis", "refuses"),
}
CLES = {"mobile.csv": ("sod", "voie"), "mobile-tuile.csv": ("sod", "voie"), "reseau.csv": ("sod",)}


def lire(chemin, nom):
    lignes = {}
    if not os.path.isfile(chemin):
        return None
    with open(chemin, encoding="utf-8", newline="") as f:
        for l in csv.DictReader(f):
            cle = tuple(l[c] for c in CLES[nom])
            lignes[cle] = tuple((c, v) for c, v in l.items() if c not in LIBRES[nom])
    return lignes


def comparer_journal(a, b, nom):
    la, lb = lire(os.path.join(a, nom), nom), lire(os.path.join(b, nom), nom)
    if la is None or lb is None:
        print("%s : absent d'un des deux dossiers" % nom)
        return 0 if la is None and lb is None else 1
    seules_a = [k for k in la if k not in lb]
    seules_b = [k for k in lb if k not in la]
    differentes = sorted((k for k in la if k in lb and la[k] != lb[k]), key=lambda k: int(k[0]))
    print("%s : %d lignes et %d lignes, %d communes, %d différentes, %d seulement dans A, %d seulement dans B" % (
        nom, len(la), len(lb), len(la) - len(seules_a), len(differentes), len(seules_a), len(seules_b)))
    for k in differentes[:5]:
        print("   %s" % ",".join(k))
        print("      A : %s" % ",".join(v for _, v in la[k]))
        print("      B : %s" % ",".join(v for _, v in lb[k]))
    return len(seules_a) + len(seules_b) + len(differentes)


def sans_delais(objet):
    if isinstance(objet, dict):
        return {c: sans_delais(v) for c, v in objet.items() if not c.startswith("delai_")}
    return objet


def comparer_bilan(a, b, nom):
    ca, cb = os.path.join(a, nom), os.path.join(b, nom)
    if not os.path.isfile(ca) or not os.path.isfile(cb):
        print("%s : absent d'un des deux dossiers" % nom)
        return 0 if not os.path.isfile(ca) and not os.path.isfile(cb) else 1
    with open(ca, encoding="utf-8") as f:
        ja = sans_delais(json.load(f))
    with open(cb, encoding="utf-8") as f:
        jb = sans_delais(json.load(f))
    if ja == jb:
        print("%s : identique (hors délais)" % nom)
        return 0
    print("%s : différent" % nom)
    print("   A : %s" % json.dumps(ja, ensure_ascii=False, sort_keys=True))
    print("   B : %s" % json.dumps(jb, ensure_ascii=False, sort_keys=True))
    return 1


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    a, b = sys.argv[1], sys.argv[2]
    ecarts = 0
    for nom in ("reseau.csv", "mobile.csv", "mobile-tuile.csv"):
        ecarts += comparer_journal(a, b, nom)
    for nom in ("bilan.json", "bilan-tuile.json"):
        ecarts += comparer_bilan(a, b, nom)
    print("IDENTIQUES" if ecarts == 0 else "DIFFÉRENTS : %d écarts" % ecarts)
    return 0 if ecarts == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
