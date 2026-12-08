# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
#
# Banc WebAssembly : compile chaque source C d'un moteur avec les options du caster (C23,
# -Werror, avertissements en plus, durci), par chaque compilateur, et compte les fichiers
# refusés et les messages par sorte. Dit si un moteur peut entrer tel quel dans `make normes`,
# ou s'il doit être construit à part (ses options, ses en-têtes en -isystem).
#
#   normes_moteurs.py COMPILE_COMMANDS_WAMR SOURCE_WASM3 "FICHIERS_WASM3" "CC..." "OPTIONS"

import collections
import json
import re
import shlex
import subprocess
import sys


def options_utiles(commande):
    """Garde les -I, -isystem et -D de la commande de construction d'origine."""
    mots = shlex.split(commande)
    garde = []
    i = 0
    while i < len(mots):
        m = mots[i]
        if m in ("-I", "-isystem", "-D") and i + 1 < len(mots):
            garde += [m, mots[i + 1]]
            i += 2
            continue
        if m.startswith(("-I", "-D", "-isystem")):
            garde.append(m)
        i += 1
    return garde


def essayer(nom, fichiers, compilateurs, options, quoi="normes"):
    for cc in compilateurs:
        refuses = 0
        sortes = collections.Counter()
        for fichier, propres in fichiers:
            r = subprocess.run([cc] + options + propres + ["-c", fichier, "-o", "/dev/null"],
                               capture_output=True, text=True, check=False)
            if r.returncode != 0 or (r.stderr.strip() and "-Werror" in options):
                refuses += 1
            for ligne in r.stderr.splitlines():
                if " error: " in ligne or " warning: " in ligne:
                    s = re.search(r"\[(-W[^\]]+)\]\s*$", ligne)
                    sortes[s.group(1) if s else "autre (erreur de langage)"] += 1
        principales = ", ".join(f"{k} {v}" for k, v in sortes.most_common(6))
        print(f"{quoi} {nom} ({cc}) : {refuses} fichiers refusés sur {len(fichiers)} ; "
              f"{sum(sortes.values())} messages ; principaux : {principales or 'aucun'}")


def main():
    if len(sys.argv) != 6:
        print("utilisation : normes_moteurs.py COMPILE_COMMANDS SOURCE_WASM3 FICHIERS CC OPTIONS", file=sys.stderr)
        sys.exit(2)
    commandes, source_wasm3, fichiers_wasm3, compilateurs, options = sys.argv[1:]
    compilateurs = compilateurs.split()
    options = shlex.split(options)
    print("== sources des moteurs compilées avec les options du caster (" + " ".join(options) + ")")
    with open(commandes, encoding="utf-8") as f:
        entrees = json.load(f)
    wamr = []
    for e in entrees:
        if e["file"].endswith(".c"):
            wamr.append((e["file"], options_utiles(e.get("command") or shlex.join(e["arguments"]))))
    essayer("WAMR", wamr, compilateurs, options)
    wasm3 = [(f"{source_wasm3}/{n}.c", ["-Dd_m3HasWASI=0", "-I", source_wasm3])
             for n in fichiers_wasm3.split()]
    essayer("wasm3", wasm3, compilateurs, options)
    # Même chose en C23 seul, sans avertissements ni -Werror : le moteur se construit-il en C23 ?
    c23 = ["-std=c23", "-O2"]
    essayer("WAMR", wamr, compilateurs, c23, "C23 sans -Werror")
    essayer("wasm3", wasm3, compilateurs, c23, "C23 sans -Werror")


main()
