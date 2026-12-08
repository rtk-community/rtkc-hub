#!/usr/bin/env python3
"""Vérifie que les clés des fichiers YAML de Ginan existent dans son analyseur de configuration.

    python3 verifier-config.py --ginan-src ~/ginan reseau.yaml stations.yaml [secret.yaml]

Lit `src/cpp/common/acsConfig.cpp` (et `enums.h` pour les numéros de messages RTCM) des sources
de Ginan comme du texte, sans rien exécuter : toute clé inconnue (faute de frappe, option
renommée d'une version à l'autre) est signalée. Ginan l'ignorerait sans erreur. Les clés
dynamiques (identifiants de récepteurs et de satellites, étiquettes de flux, alias) ne sont pas
vérifiées, leurs sous-clés le sont. Le contrôle complet reste `pea --dry-run --config …` sur le
serveur.
"""
import argparse
import re
import sys
from pathlib import Path

import yaml

# Clés dont les enfants sont des noms libres (récepteurs, satellites, constellations, flux).
DYNAMIC_PARENTS = {
    "receiver_options",
    "satellite_options",
    "receivers",
    "satellites",
    "streams",
    "messages",
    "sys_options",
}
# Constellations et codes de signaux (p. ex. « gps: l5q: » sous estimation_parameters).
SYSTEMS = {"gps", "gal", "glo", "bds", "qzs", "sbs", "leo", "irn"}
SIGNAL = re.compile(r"l\d[a-z]")
# Sous-clés connues des parents dynamiques (vérifiées malgré tout).
DYNAMIC_FIXED = {"streams": {"root_url", "labels"}}


def known_keys(src: Path) -> set:
    text = (src / "src/cpp/common/acsConfig.cpp").read_text(errors="replace")
    keys = set()
    for m in re.finditer(r'"[\s\d@!#]*([A-Za-z_][A-Za-z0-9_]*)\s*"', text):
        keys.add(m.group(1).lower())
    return keys


def rtcm_numbers(src: Path) -> set:
    text = (src / "src/cpp/common/enums.h").read_text(errors="replace")
    return {int(n) for n in re.findall(r"return\s+(\d{4});", text)}


def walk(node, path, keys, numbers, errors):
    if isinstance(node, dict):
        parent = path[-1] if path else ""
        for k, v in node.items():
            k = str(k).lower()
            here = path + [k]
            dynamic = parent in DYNAMIC_PARENTS and k not in DYNAMIC_FIXED.get(parent, set())
            # Cartes « identifiant: [fichiers ou flux] » des observations, codes RINEX 2.
            if parent.endswith("_inputs") and path[-2:-1] == ["gnss_observations"]:
                dynamic = True
            if parent in ("rnx_code_conversions", "rnx_phase_conversions"):
                dynamic = True
            if k in SYSTEMS or SIGNAL.fullmatch(k):
                dynamic = True
            if parent == "messages":
                m = re.fullmatch(r"rtcm_(\d{4})(?:_(\d{2,3}))?", k)
                if not m or int(m.group(1)) not in numbers:
                    errors.append(f"{'.'.join(here)} : message RTCM inconnu")
            elif not dynamic and k not in keys:
                errors.append(f"{'.'.join(here)} : clé inconnue de Ginan")
            walk(v, here, keys, numbers, errors)
    elif isinstance(node, list):
        for v in node:
            walk(v, path, keys, numbers, errors)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ginan-src", required=True, type=Path)
    ap.add_argument("files", nargs="+", type=Path)
    a = ap.parse_args()
    keys = known_keys(a.ginan_src)
    numbers = rtcm_numbers(a.ginan_src)
    errors = []
    for f in a.files:
        doc = yaml.safe_load(f.read_text()) or {}
        before = len(errors)
        walk(doc, [], keys, numbers, errors)
        for e in errors[before:]:
            print(f"{f.name} : {e}")
    if errors:
        print(f"{len(errors)} clé(s) inconnue(s)")
        sys.exit(1)
    print(f"{len(a.files)} fichier(s) : toutes les clés sont connues de Ginan ({len(keys)} clés lues)")


if __name__ == "__main__":
    main()
