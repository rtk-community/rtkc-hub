#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Banc de vitesse du changement de page de Vigie (protocole docs/hub-c/vigie-vitesse-criteres.md).

Mesure : sur la base PostgreSQL jetable (MH_PUB_DB_URL, tools/base_jetable.sh), crée la base, la fait
migrer par le hub, la remplit (tools/base_vigie_vitesse.sql), lance le hub optimisé (127.0.0.1
seulement, mode démonstration éteint), puis scripts/banc-vigie-vitesse.cjs (Chromium ralenti 4 ×).
Écrit le JSON brut. C'est une mesure : n'échoue pas sur un seuil.

  tools/base_jetable.sh tools/banc_vigie_vitesse.py --c build/mh-backoffice --sortie avant.json

Résumé et comparaison (sans base) :

  tools/banc_vigie_vitesse.py --resume avant.json
  tools/banc_vigie_vitesse.py --comparer avant.json apres.json
"""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import urllib.parse
from pathlib import Path

ICI = Path(__file__).resolve().parent.parent
RACINE = ICI.parent.parent
MDP = 'MotDePasseAdminFactice-0001'
NOMS = {
    'accueil.html': 'Accueil', 'bases.html': 'Bases', 'rovers.html': 'Rovers', 'alertes.html': 'Alertes',
    'statistiques.html': 'Statistiques', 'caster.html': 'Réseau › Caster', 'flux.html': 'Réseau › Flux',
    'sessions.html': 'Réseau › Sessions', 'transformations.html': 'Réseau › Transformations', 'vbs.html': 'Réseau › VBS',
    'ssr.html': 'Réseau › Calculs GNSS', 'serveur.html': 'Système › Serveur', 'secours.html': 'Système › Secours',
    'mises-a-jour.html': 'Système › Mises à jour', 'casters-publics.html': 'Système › Casters publics',
    'pages-publiques.html': 'Système › Pages publiques',
    'ressources.html': 'Système › Ressources', 'disques.html': 'Système › Déplacement SSD',
    'textes-legaux.html': 'Système › Textes légaux', 'comptes.html': 'Système › Comptes', 'systeme-donnees.html': 'Système › Données',
    'dns-repartition.html': 'Système › DNS dynamique',
}


def mesurer(binaire, sortie, tours, sans_donnees=False):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
    import base_densite  # noqa: E402  (migrer)
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    db = 'vigie_vitesse'
    base_densite.migrer(binaire, base_url, db)
    u = urllib.parse.urlsplit(base_url)
    r = subprocess.run(['true']) if sans_donnees else subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '-d', db, '-v', 'ON_ERROR_STOP=1', '-f', str(ICI / 'tools' / 'base_vigie_vitesse.sql')],
                       capture_output=True, timeout=3600)
    if r.returncode != 0:
        sys.exit('banc_vigie_vitesse : ' + r.stderr.decode(errors='replace'))
    print('banc_vigie_vitesse : ' + socle.psql(base_url, db,
          "SELECT (SELECT count(*) FROM bases WHERE state = 'active') || ' bases actives, '"
          " || (SELECT count(*) FROM bases WHERE state = 'archived') || ' archivées, '"
          " || (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client') || ' rovers connectés, '"
          " || (SELECT count(*) FROM alerts WHERE resolved_at IS NOT NULL) || ' alertes fermées'"), flush=True)
    charge0 = os.getloadavg()
    racine = Path(tempfile.mkdtemp(prefix='banc-vitesse-'))
    try:
        h = socle.Hub(Path(binaire).resolve(), base_url, db, racine / 'hub',
                      {'ADMIN_PASSWORD': MDP, 'MH_MODE_DEMO': '0', 'TZ': 'UTC', 'MH_LOG': 'info'})
        try:
            if not h.attendre():
                sys.exit('banc_vigie_vitesse : le hub ne démarre pas :\n' + h.texte()[-3000:])
            code = subprocess.run(['node', str(RACINE / 'scripts' / 'banc-vigie-vitesse.cjs'), '--hub', f'http://127.0.0.1:{h.port}',
                                   '--mdp', MDP, '--sortie', str(Path(sortie).resolve()), '--tours', str(tours)], cwd=RACINE).returncode
        finally:
            h.arreter()
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    if code != 0:
        sys.exit(f'banc_vigie_vitesse : mesure arrêtée (code {code})')
    # Charge de la machine (partagée) et version mesurée, pour lire les chiffres.
    j = json.loads(Path(sortie).read_text())
    g = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'], cwd=RACINE, capture_output=True, text=True)
    j['version'] = g.stdout.strip()
    j['charge'] = {'debut': [round(x, 2) for x in charge0], 'fin': [round(x, 2) for x in os.getloadavg()], 'coeurs': os.cpu_count()}
    Path(sortie).write_text(json.dumps(j, ensure_ascii=False, indent=1))


def med(v):
    return statistics.median(v) if v else None


def par_page(j):
    pages = {}
    for c in j['clics']:
        pages.setdefault(c['page'], []).append(c)
    res = {}
    for p, cs in pages.items():
        res[p] = {
            't_med': med([c['t_complet'] for c in cs]), 't_max': max(c['t_complet'] for c in cs),
            'premier_med': med([c['t_premier'] for c in cs if c['t_premier'] is not None]),
            'req_med': med([c['requetes'] for c in cs]), 'cache_med': med([c['en_cache'] for c in cs]),
            'octets_med': med([c['octets'] for c in cs]), 'serie_med': med([c['serie'] for c in cs]),
            'plafond': sum(1 for c in cs if c['plafond']), 'vides': sum(1 for c in cs if not c['contenu']),
            'via': sorted({c['via'] for c in cs}), 'calib_med': med([c['calib_ms'] for c in cs]),
        }
    return res


def par_route(j):
    routes = {}
    for c in j['clics']:
        for d in c['detail']:
            if d['cache'] or d['attente'] is None:
                continue
            routes.setdefault(d['url'], []).append(d['attente'])
    return {r: {'med': med(v), 'max': max(v), 'n': len(v)} for r, v in routes.items()}


def f(x, d=0):
    return '—' if x is None else (f'{x:.{d}f}' if d else str(round(x)))


def resume(j):
    pp = par_page(j)
    cal = med([c['calib_ms'] for c in j['clics']])
    lignes = [f"Version {j.get('version', '?')}, ralenti {j['ralenti']} ×, {j['tours']} tours ; calibrage : {j['calib_base_ms']} ms sans ralenti, "
              f"médiane {cal} ms pendant les tours ; charge {j.get('charge')} ; erreurs de script : {len(j['erreurs'])}", '',
              '| Page | Complète, médiane (ms) | Complète, pire (ms) | Premier rendu, médiane (ms) | Requêtes | En cache | Octets | En série |',
              '| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |']
    for p, v in pp.items():
        lignes.append(f"| {NOMS.get(p, p)} | {f(v['t_med'])} | {f(v['t_max'])} | {f(v['premier_med'])} | {f(v['req_med'])} | "
                      f"{f(v['cache_med'])} | {f(v['octets_med'])} | {f(v['serie_med'])} |")
    lignes += ['', '| Route | Attente serveur, médiane (ms) | Pire (ms) | Requêtes |', '| --- | ---: | ---: | ---: |']
    for r, v in sorted(par_route(j).items(), key=lambda kv: -kv[1]['med']):
        lignes.append(f"| `{r}` | {f(v['med'], 1)} | {f(v['max'], 1)} | {v['n']} |")
    return '\n'.join(lignes)


def comparer(av, ap):
    """Tableau avant/après par page et verdict de chaque seuil du protocole (§ 4)."""
    A, P = par_page(av), par_page(ap)
    lignes = ['| Page | Médiane avant (ms) | Médiane après (ms) | Pire avant (ms) | Pire après (ms) | Requêtes avant → après | '
              'Octets avant → après | En série avant → après | Seuils manqués |',
              '| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |']
    manques_tous = []
    for p in A:
        a, b = A[p], P.get(p)
        if not b:
            continue
        m = []
        if a['t_med'] > 1000 and not b['t_med'] <= 0.7 * a['t_med']:
            m.append('S1')
        if a['t_med'] <= 1000 and not b['t_med'] <= a['t_med'] * 1.10 + 50:
            m.append('S2')
        if not b['t_med'] <= 2000:
            m.append('S4')
        if not b['t_max'] <= a['t_max'] * 1.10 + 50:
            m.append('S5')
        if not b['req_med'] <= a['req_med']:
            m.append('S6')
        if not b['octets_med'] <= a['octets_med'] * 1.05:
            m.append('S7')
        if not (b['serie_med'] <= a['serie_med'] and b['serie_med'] <= 4):
            m.append('S8')
        if b['plafond'] or b['vides']:
            m.append('page incomplète')
        manques_tous += [(p, x) for x in m]
        lignes.append(f"| {NOMS.get(p, p)} | {f(a['t_med'])} | {f(b['t_med'])} | {f(a['t_max'])} | {f(b['t_max'])} | "
                      f"{f(a['req_med'])} → {f(b['req_med'])} | {f(a['octets_med'])} → {f(b['octets_med'])} | "
                      f"{f(a['serie_med'])} → {f(b['serie_med'])} | {', '.join(m) or 'aucun'} |")
    sa, sp = sum(v['t_med'] for v in A.values()), sum(P[p]['t_med'] for p in A if p in P)
    s3 = sp <= 0.75 * sa
    if not s3:
        manques_tous.append(('toutes', 'S3'))
    lignes += ['', f'S3 : somme des médianes {f(sa)} ms avant, {f(sp)} ms après ({100 * sp / sa:.0f} %) : {"tenu" if s3 else "manqué"}.']
    RA, RP = par_route(av), par_route(ap)
    lignes += ['', '| Route | Attente médiane avant (ms) | Après (ms) | Pire avant (ms) | Pire après (ms) | Seuil |',
               '| --- | ---: | ---: | ---: | ---: | --- |']
    for r in sorted(RA, key=lambda k: -RA[k]['med']):
        a, b = RA[r], RP.get(r)
        if not b:
            lignes.append(f"| `{r}` | {f(a['med'], 1)} | plus appelée | {f(a['max'], 1)} | — | — |")
            continue
        if a['med'] > 100:
            ok, s = b['med'] <= 100 or b['med'] <= a['med'] / 2, 'S9'
        else:
            ok, s = b['med'] <= a['med'] * 1.10 + 5 or b['med'] <= 20, 'S10'
        if not ok:
            manques_tous.append((r, s))
        lignes.append(f"| `{r}` | {f(a['med'], 1)} | {f(b['med'], 1)} | {f(a['max'], 1)} | {f(b['max'], 1)} | {s} {'tenu' if ok else 'manqué'} |")
    for r in sorted(set(RP) - set(RA)):
        lignes.append(f"| `{r}` (nouvelle) | — | {f(RP[r]['med'], 1)} | — | {f(RP[r]['max'], 1)} | — |")
    lignes += ['', 'Seuils manqués : ' + (', '.join(f'{p} ({s})' for p, s in manques_tous) if manques_tous else 'aucun') + '.']
    return '\n'.join(lignes)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', help='mh-backoffice (optimisé)')
    ap.add_argument('--sortie', help='fichier JSON des résultats bruts')
    ap.add_argument('--tours', default='5')
    ap.add_argument('--sans-donnees', action='store_true', help="hub vide (essai de l'outil seulement, pas une mesure)")
    ap.add_argument('--resume', help='résumer un fichier de résultats')
    ap.add_argument('--comparer', nargs=2, metavar=('AVANT', 'APRES'))
    a = ap.parse_args()
    if a.resume:
        print(resume(json.loads(Path(a.resume).read_text())))
    elif a.comparer:
        print(comparer(json.loads(Path(a.comparer[0]).read_text()), json.loads(Path(a.comparer[1]).read_text())))
    elif a.c and a.sortie:
        mesurer(a.c, a.sortie, a.tours, a.sans_donnees)
        print(resume(json.loads(Path(a.sortie).read_text())))
    else:
        ap.error('--c et --sortie, ou --resume, ou --comparer')


if __name__ == '__main__':
    main()
