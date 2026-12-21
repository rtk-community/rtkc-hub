#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Banc de la carte de densité (protocole : docs/hub-c/densite-rapide.md). Une mesure, pas un essai.

Base jetable (tools/base_jetable.sh) remplie par tools/base_densite.sql (60 000 sessions, 1,5 million
de positions GGA) avec le hub « avant » (sans la migration 0181), puis :
  1. hub « avant » (optimisé, migrations d'avant) : temps des requêtes, d'un ajout unitaire de point
     (10 000 requêtes d'un point, moins 10 000 requêtes vides, médiane de 3 passages), d'une purge
     (annulée) ;
  2. hub « après » (optimisé, migrations du dépôt) : démarrage (migration 0181 : remplissage de
     gga_cases), mêmes mesures ;
  3. réponses à 30 jours comparées octet pour octet entre avant et après.
Chaque requête : une à vide, puis 5 mesurées (médiane, plus court, plus long), du client HTTP, en
127.0.0.1. Résultats dans SORTIE/resultats.json et SORTIE/resultats.md.

  tools/base_jetable.sh python3 -I tools/banc_densite.py --avant /chemin/du/depot-avant \\
      --apres build/mh-backoffice --sortie build/banc-densite
"""
import argparse
import json
import os
import re
import socket
import statistics
import subprocess
import sys
import tempfile
import shutil
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
import base_densite  # noqa: E402
from essai_journaux_d4 import login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'banc_densite'
REQUETES = [('carte30', '/api/v1/rovers/stats?days=30&part=heatmap'),
            ('entiere30', '/api/v1/rovers/stats?days=30'),
            ('resume30', '/api/v1/rovers/stats?days=30&part=summary'),
            ('carte7', '/api/v1/rovers/stats?days=7&part=heatmap')]
COMPAREES = ['carte30', 'entiere30', 'resume30']  # fenêtre de 30 jours : aucune session n'en sort pendant le banc
N_MESURES = 5
N_AJOUTS = 10000


def get(port, chemin, jeton):
    tete = (f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
            f'Authorization: Bearer {jeton}\r\n\r\n')
    t0 = time.perf_counter()
    with socket.create_connection(('127.0.0.1', port), timeout=120) as s:
        s.sendall(tete.encode())
        recu = b''
        while True:
            c = s.recv(1 << 20)
            if not c:
                break
            recu += c
    dt = time.perf_counter() - t0
    m = re.match(rb'HTTP/1\.[01] (\d{3})', recu)
    brut = recu.split(b'\r\n\r\n', 1)[1] if b'\r\n\r\n' in recu else b''
    return (int(m.group(1)) if m else 0), brut, dt


def psql_fichier(base_url, chemin):
    u = urllib.parse.urlsplit(base_url)
    t0 = time.perf_counter()
    r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '-d', DB, '-v', 'ON_ERROR_STOP=1', '-f', str(chemin)], capture_output=True, timeout=3600)
    dt = time.perf_counter() - t0
    if r.returncode != 0:
        raise RuntimeError('psql : ' + r.stderr.decode(errors='replace'))
    return dt


def phase(nom, binaire, base_url, racine, extra):
    print(f'== {nom}', flush=True)
    res = {'requetes': {}, 'corps': {}}
    t0 = time.perf_counter()
    h = socle.Hub(Path(binaire).resolve(), base_url, DB, racine / nom, {'ADMIN_PASSWORD': ADMIN, 'TZ': 'UTC', **extra})
    try:
        if not h.attendre(delai=600):
            raise RuntimeError(f'{nom} : le hub ne démarre pas :\n' + h.texte()[-3000:])
        res['demarrage_s'] = round(time.perf_counter() - t0, 3)
        print(f'  démarrage (migrations comprises) : {res["demarrage_s"]} s', flush=True)
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.23')
        if st != 200 or not js:
            raise RuntimeError(f'{nom} : connexion refusée ({st})')
        jeton = js['token']
        for cle, chemin in REQUETES:
            st, brut, _ = get(h.port, chemin, jeton)  # à vide
            if st != 200:
                raise RuntimeError(f'{nom} : {chemin} : {st} {brut[:200]!r}')
            temps = []
            for _ in range(N_MESURES):
                st, brut2, dt = get(h.port, chemin, jeton)
                if st != 200 or brut2 != brut:
                    raise RuntimeError(f'{nom} : {chemin} : réponse changée entre deux lectures')
                temps.append(dt * 1000)
            res['requetes'][cle] = {'mediane_ms': round(statistics.median(temps), 1), 'min_ms': round(min(temps), 1),
                                    'max_ms': round(max(temps), 1), 'octets': len(brut)}
            res['corps'][cle] = brut
            print(f'  {chemin} : médiane {res["requetes"][cle]["mediane_ms"]} ms'
                  f' ({res["requetes"][cle]["min_ms"]}–{res["requetes"][cle]["max_ms"]}), {len(brut)} octets', flush=True)
    finally:
        code = h.arreter()
    if code != 0:
        raise RuntimeError(f'{nom} : arrêt du hub en erreur ({code})')
    # Ajout unitaire (un point par requête, comme le hub), puis retrait des points ajoutés.
    haut = socle.psql(base_url, DB, 'SELECT max(id) FROM gga_points')
    sids = socle.psql(base_url, DB, "SELECT string_agg(id::text, ',') FROM (SELECT id FROM sessions WHERE caster_id < 0"
                      " ORDER BY id DESC LIMIT 50) s").split(',')
    f = racine / f'{nom}-ajouts.sql'
    f.write_text(''.join(f"INSERT INTO gga_points (session_id, lat, lon, mountpoint) VALUES ({sids[k % len(sids)]},"
                         f" {45.0 + (k % 97) * 0.0123!r}, {2.0 + (k % 89) * 0.0171!r}, 'DENS01');\n" for k in range(N_AJOUTS)))
    vide = racine / f'{nom}-vide.sql'
    vide.write_text(''.join('SELECT 1;\n' for _ in range(N_AJOUTS)))
    g = racine / f'{nom}-retrait.sql'
    g.write_text(f'DELETE FROM gga_points WHERE id > {haut};\n')
    ecarts = []
    for _ in range(3):  # 3 fois : vide, ajouts, retrait des points ajoutés
        t_vide = psql_fichier(base_url, vide)
        t_ajouts = psql_fichier(base_url, f)
        psql_fichier(base_url, g)
        ecarts.append((t_ajouts - t_vide) / N_AJOUTS * 1000)
    res['ajout_ms'] = round(statistics.median(ecarts), 4)
    res['ajout_ms_3'] = [round(x, 4) for x in ecarts]
    print(f'  ajout unitaire : {res["ajout_ms"]} ms par point (médiane de 3, requête vide déduite : {res["ajout_ms_3"]})',
          flush=True)
    # Purge des points de plus de 25 jours (environ 5 jours de points), annulée.
    p = racine / f'{nom}-purge.sql'
    p.write_text("BEGIN;\nDELETE FROM gga_points WHERE at < now() - interval '25 days';\nROLLBACK;\n")
    res['purge_s'] = round(psql_fichier(base_url, p), 3)
    print(f'  purge de 5 jours de points (annulée) : {res["purge_s"]} s', flush=True)
    socle.psql(base_url, DB, 'VACUUM ANALYZE gga_points')
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--avant', required=True, help='dépôt construit au commit « avant » (69f893c1a)')
    ap.add_argument('--apres', required=True, help='mh-backoffice optimisé de ce dépôt')
    ap.add_argument('--sortie', required=True)
    ap.add_argument('--sessions', type=int, default=60000, help='60 000 pour la mesure ; moins pour essayer l\'outil')
    args = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    avant = Path(args.avant).resolve()
    bin_avant = avant / 'c/rtkc-hub/build/mh-backoffice'
    migr_avant = avant / 'crates/hub/migrations'
    if not bin_avant.exists() or (migr_avant / '0181_gga_cases.sql').exists():
        sys.exit('banc_densite : --avant doit être un dépôt construit sans la migration 0181')
    sortie = Path(args.sortie)
    sortie.mkdir(parents=True, exist_ok=True)
    racine = Path(tempfile.mkdtemp(prefix='banc-densite-'))
    try:
        t0 = time.perf_counter()
        base_densite.creer(str(bin_avant), base_url, DB, args.sessions, {'MH_MIGRATIONS_DIR': str(migr_avant)})
        socle.psql(base_url, DB, 'VACUUM ANALYZE')
        print(f'base générée en {time.perf_counter() - t0:.1f} s', flush=True)
        ra = phase('avant', bin_avant, base_url, racine, {'MH_MIGRATIONS_DIR': str(migr_avant)})
        rp = phase('apres', args.apres, base_url, racine, {})
        cases = socle.psql(base_url, DB, 'SELECT count(*) FROM gga_cases')
        points = socle.psql(base_url, DB, 'SELECT count(*) FROM gga_points')
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    identiques = {k: ra['corps'][k] == rp['corps'][k] for k in COMPAREES}
    for k, ok in identiques.items():
        print(f'{k} : réponse {"identique octet pour octet" if ok else "DIFFÉRENTE"} avant / après', flush=True)
    out = {'points': int(points), 'cases': int(cases), 'identiques': identiques,
           'avant': {k: v for k, v in ra.items() if k != 'corps'}, 'apres': {k: v for k, v in rp.items() if k != 'corps'},
           'charge_machine': os.getloadavg()}
    (sortie / 'resultats.json').write_text(json.dumps(out, indent=1, ensure_ascii=False) + '\n')
    lignes = ['| Mesure | Avant | Après |', '| --- | --- | --- |']
    for cle, chemin in REQUETES:
        a, p = ra['requetes'][cle], rp['requetes'][cle]
        lignes.append(f'| `{chemin}` (médiane ; min–max, ms) | {a["mediane_ms"]} ; {a["min_ms"]}–{a["max_ms"]} |'
                      f' {p["mediane_ms"]} ; {p["min_ms"]}–{p["max_ms"]} |')
    lignes.append(f'| Démarrage du hub (s) | {ra["demarrage_s"]} | {rp["demarrage_s"]} |')
    lignes.append(f'| Ajout unitaire d\'un point (ms) | {ra["ajout_ms"]} | {rp["ajout_ms"]} |')
    lignes.append(f'| Purge de 5 jours de points, annulée (s) | {ra["purge_s"]} | {rp["purge_s"]} |')
    (sortie / 'resultats.md').write_text('\n'.join(lignes) + '\n')
    print('\n'.join(lignes))


if __name__ == '__main__':
    main()
