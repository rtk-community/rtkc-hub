#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Relire les programmes effectivement construits et les options du compilateur."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys


def lire(*commande, entree=""):
    return subprocess.run(commande, input=entree, text=True, capture_output=True, check=True,
                          env=dict(os.environ, LC_ALL="C")).stdout


def options(cc, arguments, liens):
    """Les en-têtes et le compilateur confirment les options non déductibles d'un ELF final."""
    macros = lire(*shlex.split(cc), *shlex.split(arguments), "-dM", "-E", "-x", "c", "-",
                  entree="#include <features.h>\n")
    valeurs = dict(re.findall(r"^#define (\w+)[ \t]+([^\n]+)$", macros, re.M))
    erreurs = []
    if valeurs.get("__USE_FORTIFY_LEVEL") != "3":
        erreurs.append("fortification de la libc au niveau 3 attendue")
    if "__SSP_STRONG__" not in valeurs:
        erreurs.append("protection forte de pile attendue")
    if "__PIE__" not in valeurs:
        erreurs.append("compilation PIE attendue")
    if "__x86_64__" in valeurs and valeurs.get("__CET__") != "3":
        erreurs.append("protection des branchements x86_64 attendue")
    if "__aarch64__" in valeurs and not {"__ARM_FEATURE_PAC_DEFAULT", "__ARM_FEATURE_BTI_DEFAULT"} <= valeurs.keys():
        erreurs.append("protection des branchements aarch64 attendue")
    if {"__x86_64__", "__aarch64__"} & valeurs.keys() and "-fstack-clash-protection" not in shlex.split(arguments):
        erreurs.append("protection des sauts de pile attendue")
    if "noexecstack" not in liens.replace(" ", ",").split(","):
        erreurs.append("option de pile non exécutable attendue")
    return erreurs


def verifier(elf):
    erreurs = []
    if not re.search(r"^\s*Type:\s+DYN\s", elf, re.M) or not re.search(r"\(FLAGS_1\).*\bPIE\b", elf):
        erreurs.append("programme PIE attendu")
    if not re.search(r"^\s*GNU_RELRO\s", elf, re.M):
        erreurs.append("segment GNU_RELRO absent")
    if not re.search(r"\(FLAGS(_1)?\).*\b(BIND_NOW|NOW)\b", elf):
        erreurs.append("résolution immédiate absente")
    piles = [l.split() for l in elf.splitlines() if l.lstrip().startswith("GNU_STACK ")]
    if len(piles) != 1 or piles[0][-2] != "RW":
        erreurs.append("pile GNU_STACK RW attendue")
    if not re.search(r"\bUND\s+__stack_chk_fail\b", elf):
        erreurs.append("contrôle de la pile absent")
    return erreurs


def contre_epreuves():
    """Un seul champ modifié à la fois sur un relevé fabriqué."""
    texte = """  Type: DYN (Position-Independent Executable file)
  GNU_STACK 0 0 0 0 0 RW 0x10
  GNU_RELRO 0 0 0 0 0 R 0x1
  0x0000001e (FLAGS) BIND_NOW
  0x6ffffffb (FLAGS_1) Flags: PIE
  1: 0 0 FUNC GLOBAL DEFAULT UND __stack_chk_fail@GLIBC_2.4 (2)
"""
    assert not verifier(texte)
    for champ in ("DYN", "GNU_RELRO", "GNU_STACK", "BIND_NOW", "PIE", "__stack_chk_fail"):
        assert verifier(texte.replace(champ, "absent")), champ
    assert verifier(texte.replace("RW ", "RWE "))
    print("Contrôle ELF, sept contre-épreuves réussies")


def principal():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", required=True)
    p.add_argument("--compilation", required=True)
    p.add_argument("--liens", required=True)
    p.add_argument("programmes", type=Path, nargs="+")
    args = p.parse_args()
    contre_epreuves()
    erreurs = options(args.cc, args.compilation, args.liens)
    for f in args.programmes:
        elf = lire("readelf", "-W", "-h", "-l", "-d", "--dyn-syms", str(f))
        refus = verifier(elf)
        erreurs.extend(f"{f} : {m}" for m in refus)
        if not refus:
            print(f"{f} conforme")
    for e in erreurs:
        print(e, file=sys.stderr)
    return int(bool(erreurs))


if __name__ == "__main__":
    sys.exit(principal())
