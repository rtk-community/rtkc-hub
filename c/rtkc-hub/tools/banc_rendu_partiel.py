#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Banc du rendu partiel de Vigie (protocole docs/hub-c/rendu-partiel.md) : pour chaque taille
« bases,rovers », un hub C neuf (base jetable, 127.0.0.1 seulement, mode démonstration allumé,
MH_MODE_DEMO_TAILLE), puis les pages de Vigie mesurées dans Chromium (scripts/banc-vigie-rendu-partiel.cjs).
Écrit un fichier JSON par taille et un tableau en Markdown. C'est une mesure : il n'échoue pas sur un
seuil, seulement si le hub ne démarre pas ou si le script de mesure s'arrête.
Lancé par « make banc-rendu-partiel TAILLES="12,20 2500,20000" » (sous tools/base_jetable.sh)."""
import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)

ICI = Path(__file__).resolve().parent.parent
RACINE = ICI.parent.parent
MDP = 'MotDePasseAdminFactice-0001'


def mesurer(binaire, base_url, racine, taille, sortie, duree, pages):
    nom = 'rendu_' + taille.replace(',', '_')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {nom}')
    h = socle.Hub(binaire, base_url, nom, racine / nom, {'ADMIN_PASSWORD': MDP, 'MH_MODE_DEMO': '1', 'MH_MODE_DEMO_TAILLE': taille,
                                                       'TZ': 'UTC', 'MH_LOG': 'info'})
    try:
        if not h.attendre():
            raise RuntimeError(f'le hub ne démarre pas ({taille}) : {h.texte()[-2000:]}')
        fichier = sortie / f'{nom}.json'
        cmd = ['node', str(RACINE / 'scripts' / 'banc-vigie-rendu-partiel.cjs'), '--hub', f'http://127.0.0.1:{h.port}', '--mdp', MDP,
               '--sortie', str(fichier), '--duree', str(duree)]
        if pages:
            cmd += ['--pages', pages]
        code = subprocess.run(cmd, cwd=RACINE).returncode
    finally:
        h.arreter()
    if code != 0:
        raise RuntimeError(f'mesure arrêtée ({taille}, code {code})')
    j = json.loads(fichier.read_text())
    j['taille'] = taille
    fichier.write_text(json.dumps(j, ensure_ascii=False, indent=1))
    return j


def tableau(resultats):
    v = lambda x: '—' if x is None else str(x)  # noqa: E731
    lignes = ['| Taille | Page | Premier affichage (ms) | Total (ms) | Redessins complets | Nœuds remplacés | Sauts | Focus perdu | Saisie perdue | Volets refermés |',
              '| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |']
    for j in resultats:
        for p in j['pages']:
            lignes.append(f"| {j['taille']} | {p['page']} | {v(p.get('premier_ms'))} | {v(p.get('total_ms'))} | {v(p.get('complets'))} | {v(p.get('remplaces'))} | "
                          f"{v(p.get('sauts'))} | {v(p.get('focus_perdu'))} | {v(p.get('saisie_perdue'))} | {v(p.get('volets_refermes'))} |")
    lignes.append('')
    for j in resultats:
        lignes.append(f"- {j['taille']} : erreurs de script : {len(j['erreurs'])}")
    return '\n'.join(lignes)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (optimisé)')
    ap.add_argument('--tailles', default='12,20 2500,20000')
    ap.add_argument('--sortie', required=True, help='dossier des résultats JSON')
    ap.add_argument('--duree', default='180', help='secondes ouvertes (180 selon le protocole)')
    ap.add_argument('--pages', help='seulement ces pages (accueil,bases,…)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    sortie = Path(a.sortie)
    sortie.mkdir(parents=True, exist_ok=True)
    res = []
    with tempfile.TemporaryDirectory(prefix='banc-rendu-') as d:
        for t in a.tailles.split():
            res.append(mesurer(Path(a.c).resolve(), base_url, Path(d), t, sortie, a.duree, a.pages))
    texte = tableau(res)
    (sortie / 'tableau.md').write_text(texte + '\n')
    print(texte)
    return 0


if __name__ == '__main__':
    sys.exit(main())
