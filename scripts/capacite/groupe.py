#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Parent privé du banc. Aucun changement des contrôleurs de l'hôte."""
import argparse
from pathlib import Path
import re
import sys

from ressources import montages


def bornes(racines, nom, quota, memoire, apres):
    """Docker crée lui-même les slices systemd. Avec cgroupfs, préparer avant le lancement."""
    if not re.fullmatch(r"cap[0-9]+(?:\.slice)?", nom):
        raise ValueError("nom de groupe invalide")
    if nom.endswith(".slice") != apres:
        raise ValueError("pilote incompatible")
    chemins = {}
    for cle in ("cpu", "memory"):
        controle = cle if cle in racines else ""
        racine, point = racines[controle]
        if racine != "/":
            raise ValueError("parent masqué")
        chemins[cle] = (1 if controle else 2, point / nom)
    # Le groupe doit être réservé au projet créé pour ce palier.
    for d in {d for _, d in chemins.values()}:
        if not apres:
            d.mkdir()
            if (d / "cgroup.subtree_control").exists():
                activation = " ".join("+" + k for k, (v, p) in chemins.items() if p == d and v == 2)
                (d / "cgroup.subtree_control").write_text(activation)
        elif not d.is_dir():
            raise ValueError("slice du banc absente")
    v, cpu = chemins["cpu"]
    if v == 2:
        (cpu / "cpu.max").write_text(f"{quota} 100000")
    else:
        (cpu / "cpu.cfs_period_us").write_text("100000")
        (cpu / "cpu.cfs_quota_us").write_text(str(quota))
    v, mem = chemins["memory"]
    (mem / ("memory.max" if v == 2 else "memory.limit_in_bytes")).write_text(str(memoire))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action", choices=("avant", "apres", "retirer", "libre"))
    p.add_argument("nom")
    p.add_argument("quota", type=int)
    p.add_argument("memoire", type=int)
    a = p.parse_args()
    if not re.fullmatch(r"cap[0-9]+(?:\.slice)?", a.nom):
        p.error("nom de groupe invalide")
    racines = montages(Path("/proc"))
    if a.action in ("retirer", "libre"):
        for racine, point in set(racines.values()):
            d = point / a.nom
            if racine == "/" and d.exists():
                if a.action == "libre":
                    raise ValueError("groupe déjà présent")
                if not a.nom.endswith(".slice"):
                    d.rmdir()
    else:
        bornes(racines, a.nom, a.quota, a.memoire, a.action == "apres")


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, ValueError) as e:
        print("groupe de contrôle indisponible :", type(e).__name__, file=sys.stderr)
        sys.exit(4)
