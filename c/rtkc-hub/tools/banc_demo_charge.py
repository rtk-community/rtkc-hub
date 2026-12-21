#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Banc de charge du mode démonstration (protocole docs/hub-c/banc-demo-charge.md) : pour chaque taille
« bases,rovers », un hub C neuf (base jetable, 127.0.0.1 seulement, mode démonstration allumé,
MH_MODE_DEMO_TAILLE), puis les vues de Vigie mesurées dans Chromium (scripts/banc-vigie-demo-charge.cjs).
Écrit un fichier JSON par taille et un tableau en Markdown. C'est une mesure : il n'échoue pas sur un
seuil, seulement si le hub ne démarre pas ou si le script de mesure s'arrête.
Lancé par « make banc-demo-charge TAILLES="12,20 10000,100000" » (sous tools/base_jetable.sh)."""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)

ICI = Path(__file__).resolve().parent.parent
RACINE = ICI.parent.parent
MDP = 'MotDePasseAdminFactice-0001'


def rss_mo(pid):
    try:
        m = re.search(r'VmRSS:\s+(\d+) kB', Path(f'/proc/{pid}/status').read_text())
        return round(int(m.group(1)) / 1024) if m else None
    except OSError:
        return None


def mesurer(binaire, base_url, racine, taille, sortie, captures, dsf, vues):
    nom = 'banc_' + taille.replace(',', '_')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {nom}')
    h = socle.Hub(binaire, base_url, nom, racine / nom, {'ADMIN_PASSWORD': MDP, 'MH_MODE_DEMO': '1', 'MH_MODE_DEMO_TAILLE': taille,
                                                       'TZ': 'UTC', 'MH_LOG': 'info'})
    try:
        if not h.attendre():
            raise RuntimeError(f'le hub ne démarre pas ({taille}) : {h.texte()[-2000:]}')
        rss0 = rss_mo(h.p.pid)
        fichier = sortie / f'{nom}.json'
        cmd = ['node', str(RACINE / 'scripts' / 'banc-vigie-demo-charge.cjs'), '--hub', f'http://127.0.0.1:{h.port}', '--mdp', MDP,
               '--sortie', str(fichier), '--dsf', str(dsf)]
        if captures:
            cmd += ['--captures', str(Path(captures) / nom)]
        if vues:
            cmd += ['--vues', vues]
        code = subprocess.run(cmd, cwd=RACINE).returncode
        rss1 = rss_mo(h.p.pid)
    finally:
        h.arreter()
    if code != 0:
        raise RuntimeError(f'mesure arrêtée ({taille}, code {code})')
    gen = re.search(r'tiré en (\d+) ms', h.texte())
    j = json.loads(fichier.read_text())
    j.update({'taille': taille, 'hub_rss_demarrage_mo': rss0, 'hub_rss_fin_mo': rss1, 'tirage_ms': int(gen.group(1)) if gen else None})
    fichier.write_text(json.dumps(j, ensure_ascii=False, indent=1))
    return j


def tableau(resultats):
    lignes = ['| Taille | Vue | Affichage (ms) | API (Ko) | Plus grosse (Ko) | Serveur max (ms) | DOM | SVG (carte la plus chargée) | Lignes | Repères vus / pastilles |',
              '| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |']
    for j in resultats:
        for v in j['vues']:
            e = v['elements']
            lignes.append(f"| {j['taille']} | {v['vue']} | {v['affichage_ms']}{' (délai dépassé)' if v['delai'] else ''} | {round(v['api_octets'] / 1024)} | "
                          f"{round(v['api_max'] / 1024)} | {v['serveur_max_ms']} | {e.get('dom')} | {e.get('svg_carte_max')} | {e.get('lignes')} | "
                          f"{e.get('reperes_vus')} / {e.get('pastilles')} |")
    lignes.append('')
    for j in resultats:
        lignes.append(f"- {j['taille']} : jeu tiré en {j['tirage_ms']} ms ; mémoire du hub {j['hub_rss_demarrage_mo']} Mo au démarrage, "
                      f"{j['hub_rss_fin_mo']} Mo après les mesures ; erreurs de script : {len(j['erreurs'])}")
    return '\n'.join(lignes)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (optimisé)')
    ap.add_argument('--tailles', default='12,20 10000,100000')
    ap.add_argument('--sortie', required=True, help='dossier des résultats JSON')
    ap.add_argument('--captures', help='dossier des captures')
    ap.add_argument('--dsf', default='1', help='deviceScaleFactor des captures')
    ap.add_argument('--vues', help='seulement ces vues (accueil,bases-france,fiche,rovers,carte,sessions,statistiques)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    sortie = Path(a.sortie)
    sortie.mkdir(parents=True, exist_ok=True)
    res = []
    with tempfile.TemporaryDirectory(prefix='banc-demo-') as d:
        for t in a.tailles.split():
            res.append(mesurer(Path(a.c).resolve(), base_url, Path(d), t, sortie, a.captures, a.dsf, a.vues))
    texte = tableau(res)
    (sortie / 'tableau.md').write_text(texte + '\n')
    print(texte)
    return 0


if __name__ == '__main__':
    sys.exit(main())
