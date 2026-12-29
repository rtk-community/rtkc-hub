#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Les étapes de la tâche « Hub C contre hub Rust » ne lancent aucun programme Rust.

Sortie du Rust, étape 1 bis (docs/hub-c/sortie-du-rust.md). La tâche « Hub C contre hub Rust » de
c23-preuves.yml fait `make normes`, `make check EXIGER_RUST=1` et `make verif-csp RUST=…` ; depuis
les gels des étapes 4 à 7, toutes leurs comparaisons au Rust lisent les références figées
(tests/reference-rust). Ce contrôle le prouve à chaque `make check`, pour que la construction du
hub Rust puisse quitter cette tâche sans qu'une comparaison au Rust vivant ne revienne en silence :

  1. `make -n -B` des mêmes cibles, avec les mêmes variables que la CI (RUST=…, EXIGER_RUST=1), et
     CARGO_TARGET_DIR posé sur un dossier-sonde dans l'environnement : tous les chemins Rust par
     défaut du Makefile (hub, oracles, rtkc-mcp) passent par la sonde. Aucune ligne de commande ne
     doit citer la sonde, un dossier target/debug ou target/release, un oracle hub-…-oracle, ni
     cargo ;
  2. chaque script lancé par ces lignes (et, pour Python, les modules locaux qu'il importe) ne
     doit citer ni target/debug, ni target/release, ni un oracle hub-…-oracle, ni cargo.

  sans_rust_check.py [--en-plus FICHIER.mk]… [--cibles CIBLE…]
      --en-plus : makefile lu en plus (essai du contrôle, tools/essai_sans_rust_check.py)

Code 0 : rien de Rust ; 1 : au moins une ligne ou un script cité, avec la liste.
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
HUB = ICI.parent
SONDE = '/sans-rust-sonde'
# Les étapes de la tâche (c23-preuves.yml) et leurs variables.
CIBLES = ['normes', 'check', 'verif-csp']
VARIABLES = [f'RUST={SONDE}/debug/backoffice', 'EXIGER_RUST=1']
INTERDIT_LIGNE = re.compile(re.escape(SONDE) + r'|target/(?:debug|release)/|\bhub-[a-z]+-oracle\b|(?<![\w-])cargo\b')
INTERDIT_SCRIPT = re.compile(r'target/(?:debug|release)/|\bcargo +(?:build|run|test)\b|CARGO_TARGET_DIR')
SCRIPT = re.compile(r'(?<![\w.-])((?:/|\.\./|[\w-]+/)[\w./-]*\.(?:py|sh|cjs|mjs|js))\b')
IMPORT = re.compile(r'^\s*(?:import|from)\s+([A-Za-z_]\w*)', re.M)
# Ce contrôle et son essai citent les motifs qu'ils cherchent.
SOI = {ICI / 'sans_rust_check.py', ICI / 'essai_sans_rust_check.py'}
# Citations permises, une par une, avec leur raison (fichier relatif à c/rtkc-hub, texte exact).
PERMIS = {
    ('tools/verif_csp.py', "'make verif-csp-figer RUST=…/target/debug/backoffice'"):
        'texte de la commande de gel écrit dans le LISEZ-MOI (mode --figer, cible verif-csp-figer)',
    # (Lus parce que make essai-roles-station importe les outils de la chaîne, qui s'en servent.)
    ('tools/verif_integration.py', "'make verif-integration-figer RUST=…/target/debug/backoffice'"):
        'texte de la commande de gel écrit dans le LISEZ-MOI (mode --figer, cible verif-integration-figer)',
    ('tools/verif_hub_complet.py', "f'make verif-hub-complet-figer RUST=…/target/debug/backoffice (--secondes {args.secondes})'"):
        'texte de la commande de gel écrit dans le LISEZ-MOI (mode --figer, cible verif-hub-complet-figer)',
}


def lignes_seche(cibles, en_plus):
    env = {k: v for k, v in os.environ.items() if k not in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL', 'MAKEOVERRIDES')}
    env['CARGO_TARGET_DIR'] = SONDE
    cmd = [os.environ.get('MAKE_SONDE', 'make'), '-n', '-B', '--no-print-directory', '-C', str(HUB)]
    if en_plus:
        cmd += ['-f', 'Makefile'] + [x for f in en_plus for x in ('-f', str(Path(f).resolve()))]
    p = subprocess.run(cmd + cibles + VARIABLES, env=env, capture_output=True, text=True)
    if p.returncode != 0:
        sys.exit(f'sans-rust-check : make -n {" ".join(cibles)} en échec (code {p.returncode})\n{p.stderr[-2000:]}')
    return p.stdout.splitlines()


def chemin(nom):
    p = Path(nom) if nom.startswith('/') else HUB / nom
    return p.resolve() if p.is_file() else None


def scripts_de(lignes):
    vus = []
    for l in lignes:
        for m in SCRIPT.finditer(l):
            p = chemin(m.group(1))
            if p and p not in vus:
                vus.append(p)
    # Modules Python locaux importés (dossier du script), de proche en proche.
    i = 0
    while i < len(vus):
        p = vus[i]
        i += 1
        if p.suffix != '.py':
            continue
        for mod in IMPORT.findall(p.read_text(encoding='utf-8', errors='replace')):
            q = p.parent / f'{mod}.py'
            if q.is_file() and q.resolve() not in vus:
                vus.append(q.resolve())
    return vus


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--en-plus', action='append', default=[])
    ap.add_argument('--cibles', nargs='+', default=CIBLES)
    a = ap.parse_args()
    lignes = lignes_seche(a.cibles, a.en_plus)
    # ORACLE_FIGE_NOM=… nomme l'oracle dont tools/oracle_fige.py rejoue les réponses figées : un nom,
    # pas un programme lancé.
    defauts = [f'ligne de commande : {l.strip()[:220]}' for l in lignes
               if INTERDIT_LIGNE.search(re.sub(r'ORACLE_FIGE_NOM=\S+', '', l))]
    scripts = scripts_de(lignes)
    for s in scripts:
        if s in SOI:
            continue
        for n, l in enumerate(s.read_text(encoding='utf-8', errors='replace').splitlines(), 1):
            rel = str(s.relative_to(HUB)) if s.is_relative_to(HUB) else str(s)
            if INTERDIT_SCRIPT.search(l) and not any(f == rel and x in l for f, x in PERMIS):
                defauts.append(f'script {s}:{n} : {l.strip()[:200]}')
    for d in defauts:
        print(f'  RUST  {d}')
    cib = ' '.join(a.cibles)
    if defauts:
        print(f'sans-rust-check : {len(defauts)} appel(s) au Rust dans make {cib} (sortie du Rust : '
              'une comparaison au Rust vivant doit lire une référence figée, tests/reference-rust)')
        return 1
    print(f'sans-rust-check : make {cib} : {len(lignes)} lignes de commande et {len(scripts)} scripts lus, '
          'aucun programme Rust, aucun oracle, aucun cargo')
    return 0


if __name__ == '__main__':
    sys.exit(main())
