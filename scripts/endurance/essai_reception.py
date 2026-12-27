#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Recette courte des sorties, avec fins filtrées et bascule sans nouvelle GGA."""
from pathlib import Path
import socket
import subprocess
import sys


def main():
    if {n for _, n in socket.if_nameindex()} != {"lo"}:
        raise RuntimeError("essai réservé à une boucle locale isolée")
    if len(sys.argv) != 2:
        raise SystemExit("indiquer le dossier du caster préparé")
    scripts = Path(__file__).resolve().parents[1]
    for chemin, options in [
            ("temoin_rtcm/test_livraison.py", []),
            ("endurance/test_continuite.py", []),
            ("continuite/reception.py", [sys.argv[1], "--verifier-fin"]),
            ("endurance/essai_chemins.py", [sys.argv[1]])]:
        subprocess.run([sys.executable, "-I", "-B", str(scripts / chemin), *options],
                       check=True, timeout=120)


if __name__ == "__main__":
    main()
