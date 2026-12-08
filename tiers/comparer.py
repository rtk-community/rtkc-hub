#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Rapport des différences entre deux versions d'une bibliothèque de tiers/ (tiers/tiers.sh essayer).

    comparer.py [--titre T] [--sources ANCIENNE NOUVELLE] JEUX_ANCIENS JEUX_NOUVEAUX
    comparer.py --essai

Fichiers .pos (positions) : époques, qualité (1 fixé, 2 flottant…), écart 3D sur les époques
communes. Fichiers RINEX : lignes comparées, sans les lignes d'en-tête qui changent à chaque
passage (« PGM / RUN BY / DATE », « COMMENT »). Code 0 si tout est identique, 1 sinon.
Ce rapport détecte un changement ; il ne dit pas lequel est juste (AGENTS.md § 4 ter pour une mesure).
"""
import hashlib
import math
import sys
import tempfile
from pathlib import Path

VOLATILES = ("PGM / RUN BY / DATE", "COMMENT")


def lignes_pos(p):
    entete, donnees = [], {}
    for l in p.read_text(errors="replace").splitlines():
        if l.startswith("%"):
            entete.append(l)
            continue
        c = l.split()
        if len(c) < 6:
            continue
        try:
            donnees[c[0] + " " + c[1]] = (float(c[2]), float(c[3]), float(c[4]), int(c[5]), l)
        except ValueError:
            continue
    return donnees


def ecef(lat, lon, h):
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo),
            (n * (1 - e2) + h) * math.sin(la))


def qualites(d):
    q = {}
    for v in d.values():
        q[v[3]] = q.get(v[3], 0) + 1
    return ", ".join("Q%d : %d" % (k, q[k]) for k in sorted(q)) or "aucune"


def comparer_pos(a, b):
    da, db = lignes_pos(a), lignes_pos(b)
    if [v[4] for v in da.values()] == [v[4] for v in db.values()]:
        return True, "identique (%d époques ; %s)" % (len(da), qualites(da))
    communes = sorted(set(da) & set(db))
    ecarts = []
    for t in communes:
        if da[t][:3] != db[t][:3]:
            pa, pb = ecef(*da[t][:3]), ecef(*db[t][:3])
            ecarts.append(math.dist(pa, pb))
    q_change = sum(1 for t in communes if da[t][3] != db[t][3])
    # Autres colonnes (satellites, écarts types, âge, ratio de validation) : ligne changée sans
    # que la position ni la qualité ne changent.
    autres = sum(1 for t in communes if da[t][4] != db[t][4] and da[t][:4] == db[t][:4])
    txt = ("DIFFÉRENT : époques %d → %d (communes %d) ; qualité avant [%s], après [%s] ; "
           "qualité changée sur %d époques ; position changée sur %d époques"
           % (len(da), len(db), len(communes), qualites(da), qualites(db), q_change, len(ecarts)))
    if autres:
        txt += " ; autres colonnes seules (satellites, écarts types, ratio…) changées sur %d époques" % autres
    if ecarts:
        ecarts.sort()
        txt += ", écart 3D médian %.4f m, max %.4f m" % (ecarts[len(ecarts) // 2], ecarts[-1])
    return False, txt


def lignes_rinex(p):
    return [l for l in p.read_text(errors="replace").splitlines() if not any(v in l for v in VOLATILES)]


def comparer_rinex(a, b):
    la, lb = lignes_rinex(a), lignes_rinex(b)
    if la == lb:
        return True, "identique (%d lignes)" % len(la)
    diff = sum(1 for x, y in zip(la, lb) if x != y) + abs(len(la) - len(lb))
    premiere = next((i for i, (x, y) in enumerate(zip(la, lb)) if x != y), min(len(la), len(lb)))
    return False, "DIFFÉRENT : %d → %d lignes, %d lignes changées, première à la ligne %d" % (
        len(la), len(lb), diff, premiere + 1)


def empreintes(d):
    return {p.relative_to(d).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(d.rglob("*")) if p.is_file() and p.name not in ("MANIFESTE.sha256", "ORIGINE")}


def rapport(titre, sources, ja, jb):
    out = ["# Bac à sable : %s" % titre, ""]
    if sources:
        ea, eb = empreintes(Path(sources[0])), empreintes(Path(sources[1]))
        ajoutes = sorted(set(eb) - set(ea))
        retires = sorted(set(ea) - set(eb))
        changes = sorted(f for f in set(ea) & set(eb) if ea[f] != eb[f])
        out += ["## Sources", "",
                "%d fichiers changés, %d ajoutés, %d retirés." % (len(changes), len(ajoutes), len(retires)), ""]
        for nom, liste in (("Changés", changes), ("Ajoutés", ajoutes), ("Retirés", retires)):
            if liste:
                out += ["%s :" % nom, ""] + ["- `%s`" % f for f in liste[:200]]
                if len(liste) > 200:
                    out.append("- … et %d autres" % (len(liste) - 200))
                out.append("")
    out += ["## Jeux d'essai (données publiques de RTKLIB-EX)", "", "| Jeu | Résultat |", "|---|---|"]
    tout = True
    noms = sorted({p.name for p in Path(ja).iterdir()} | {p.name for p in Path(jb).iterdir()})
    if not noms:
        tout = False
        out.append("| (aucun) | DIFFÉRENT : aucun fichier produit |")
    for n in noms:
        a, b = Path(ja) / n, Path(jb) / n
        if not a.is_file() or not b.is_file():
            ok, txt = False, "DIFFÉRENT : produit par une seule version (%s)" % ("ancienne" if a.is_file() else "nouvelle")
        elif n.endswith(".pos"):
            ok, txt = comparer_pos(a, b)
        else:
            ok, txt = comparer_rinex(a, b)
        tout = tout and ok
        out.append("| `%s` | %s |" % (n, txt))
    out += ["", "**Verdict : %s**" % ("IDENTIQUE sur tous les jeux" if tout else
                                       "DIFFÉRENT : à lire avant d'adopter (une mesure suit AGENTS.md § 4 ter)"), ""]
    return tout, "\n".join(out)


def essai():
    with tempfile.TemporaryDirectory() as t:
        r = Path(t)
        a, b = r / "a", r / "b"
        a.mkdir()
        b.mkdir()
        pos = "%% entete\n2005/04/02 00:00:00.000   35.0  139.0  50.0   1   8\n2005/04/02 00:00:30.000   35.0  139.0  50.0   2   8\n"
        (a / "j.pos").write_text(pos)
        (b / "j.pos").write_text(pos.replace("% entete", "% autre"))
        (a / "j.obs").write_text("x   PGM / RUN BY / DATE\nligne\n")
        (b / "j.obs").write_text("y   PGM / RUN BY / DATE\nligne\n")
        ok, txt = rapport("essai", None, a, b)
        if not ok or "IDENTIQUE" not in txt:
            print("essai : jeux identiques non reconnus\n" + txt)
            return 1
        (b / "j.pos").write_text(pos.replace("50.0   2", "50.1   1"))
        (b / "j.obs").write_text("y   PGM / RUN BY / DATE\nautre\n")
        ok, txt = rapport("essai", None, a, b)
        if ok or "écart 3D médian 0.1000 m" not in txt or "1 lignes changées" not in txt or "Q1 : 2" not in txt:
            print("essai : différence non rapportée\n" + txt)
            return 1
        ligne = "2005/04/02 00:00:00.000   35.0  139.0  50.0   1   8"
        (b / "j.pos").write_text(pos.replace(ligne, ligne + "   309.7"))
        (a / "j.pos").write_text(pos.replace(ligne, ligne + "   309.6"))
        ok, txt = rapport("essai", None, a, b)
        if ok or "position changée sur 0 époques" not in txt or "changées sur 1 époques" not in txt:
            print("essai : autre colonne non rapportée\n" + txt)
            return 1
        (b / "j.obs").unlink()
        ok, txt = rapport("essai", None, a, b)
        if ok or "produit par une seule version (ancienne)" not in txt:
            print("essai : fichier manquant non rapporté\n" + txt)
            return 1
    print("essai : ok")
    return 0


def main(args):
    if args == ["--essai"]:
        return essai()
    titre, sources = "", None
    while args and args[0].startswith("--"):
        if args[0] == "--titre":
            titre, args = args[1], args[2:]
        elif args[0] == "--sources":
            sources, args = args[1:3], args[3:]
        else:
            sys.exit(__doc__)
    if len(args) != 2:
        sys.exit(__doc__)
    ok, txt = rapport(titre, sources, args[0], args[1])
    print(txt)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
