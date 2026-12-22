#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Carte de densité sur gga_cases (migration 0181) : même résultat, au bit près, que l'ancien calcul
sur les points (docs/hub-c/densite-rapide.md).

Base jetable générée par tools/base_densite.sql (3 000 sessions, 75 000 points), plus les points en
limite de case de tools/essai_rovers_carte.py (x,x5, voisins flottants, NaN, infinis, |x| ≥ 1000),
écrits AVANT la migration 0181 : la migration doit remplir gga_cases avec les points déjà là. Puis,
après chaque écriture de gga_points, on vérifie :

  1. gga_cases est exactement le décompte des points par (session, round(lat::numeric, 1),
     round(lon::numeric, 1)) : ni case en trop (rien n'est gardé après le dernier point, RGPD), ni
     case manquante, ni compteur faux ;
  2. la carte servie (MH_CARTE_CASES_SQL) a le même texte JSON que l'ancien calcul sur les points
     (MH_CARTE_SQL, celui de la branche précédente), et la requête entière de rovers/stats le même
     texte que celle du hub Rust (SQL_ROVERS_STATS), dans la même transaction, pour plusieurs
     fenêtres et points de montage.

Écritures : purge par l'âge (comme mh-poller), effacement de sessions (comme l'effacement d'un
appareil), suppression d'une partie des points d'une case, modification de positions et de
sessions, ajouts en lot, écritures concurrentes (5 clients à la fois sur les mêmes sessions et les
mêmes cases : ajouts unitaires, suppressions, purges), vidage (TRUNCATE). Enfin le hub (assainisseurs)
sert part=heatmap : même carte que l'ancien calcul.

Lancé par « make essai-densite » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
import essai_rovers_carte as rc  # noqa: E402
import base_densite  # noqa: E402
import donnees_hub  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

ICI = Path(__file__).resolve().parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_densite'
ECHECS = []
PARAMS = [['30::int4', 'NULL'], ['7::int4', 'NULL'], ['1::int4', 'NULL'], ['365::int4', 'NULL'],
          ['30::int4', "'DENS03'"], ['30::int4', "'VDENS'"], ['7::int4', "'B1'"], ['30::int4', "'AUCUNE'"]]
SEULE = "\"SELECT json_build_object('days', $1, 'mountpoint', $2::text, 'heatmap', \" {} \")\""
RECOMPTE = ("SELECT session_id, round(lat::numeric, 1) AS lat, round(lon::numeric, 1) AS lon, count(*) AS points"
            " FROM gga_points GROUP BY 1, 2, 3")


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def psql_long(base_url, sql, timeout=600):
    u = urllib.parse.urlsplit(base_url)
    r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '-d', DB, '-v', 'ON_ERROR_STOP=1', '-Atqc', sql], capture_output=True, timeout=timeout)
    if r.returncode != 0:
        raise RuntimeError('psql : ' + r.stderr.decode(errors='replace'))
    return r.stdout.decode().strip()


def comparer(base_url, quoi, avant, apres, params):
    sql = ('BEGIN; CREATE TEMP TABLE essai_a AS SELECT (' + rc.sub(avant, params) + ')::text AS j;'
           ' CREATE TEMP TABLE essai_b AS SELECT (' + rc.sub(apres, params) + ')::text AS j;'
           ' SELECT (a.j = b.j)::text || chr(10) || length(a.j) FROM essai_a a, essai_b b; ROLLBACK;')
    egal, _, n = psql_long(base_url, sql).partition('\n')
    verifier(egal == 'true', f'{quoi} : même texte JSON ({", ".join(params)} ; {n} octets)')


class Requetes:
    def __init__(self, cc):
        self.rust = rc.tableau_c(ICI / 'src/sql_rust.h', 'SQL_ROVERS_STATS')
        self.servie = rc.tableau_c(ICI / 'build/gen/rovers_stats_carte.h', 'SQL_ROVERS_STATS_CARTE')
        self.ancienne, self.nouvelle = rc.macros(cc, 'src/rovers_carte_sql.h', [
            SEULE.format('MH_CARTE_SQL(MH_RS_SESSIONS, "")'), 'MH_SQL_ROVERS_CARTE_SEULE'])


def controler(base_url, req, etape):
    """Invariant de gga_cases, puis ancien et nouveau calcul, après l'étape `etape`."""
    r = psql_long(base_url, f"SELECT (SELECT count(*) FROM ({RECOMPTE} EXCEPT SELECT * FROM gga_cases) x) || ' ' ||"
                  f" (SELECT count(*) FROM (SELECT * FROM gga_cases EXCEPT {RECOMPTE}) y) || ' ' ||"
                  " (SELECT count(*) FROM gga_cases) || ' ' || (SELECT count(*) FROM gga_points)")
    manq, trop, n, pts = r.split()
    verifier(manq == '0' and trop == '0', f'{etape} : gga_cases = décompte des points ({n} cases, {pts} points ;'
             f' {manq} manquante(s), {trop} en trop)')
    for p in PARAMS:
        comparer(base_url, f'{etape} : carte (ancien calcul sur les points / gga_cases)', req.ancienne, req.nouvelle, p)
    for p in PARAMS[:2] + PARAMS[4:6]:
        comparer(base_url, f'{etape} : rovers/stats (Rust / hub C)', req.rust, req.servie, p)


def concurrence(base_url, racine):
    """5 clients à la fois sur 20 sessions et leurs cases ; rend les erreurs vues."""
    ids = psql_long(base_url, "SELECT string_agg(id::text, ',') FROM (SELECT id FROM sessions"
                    " WHERE caster_id < 0 ORDER BY id LIMIT 20) s")
    s = [int(x) for x in ids.split(',')]
    scripts = []
    for w in range(3):  # ajouts unitaires (comme le hub : un point par requête), mêmes cases
        lignes = []
        for k in range(600):
            sid = s[(k * 7 + w) % len(s)]
            lat = 45.0 + ((k + w) % 3) * 0.1 + (k % 17) * 0.001
            lignes.append(f"INSERT INTO gga_points (session_id, lat, lon) VALUES ({sid}, {lat!r}, {2.0 + (k % 2) * 0.1!r});")
        scripts.append(lignes)
    lignes = []
    for k in range(300):  # suppressions de quelques points d'une session
        sid = s[k % len(s)]
        lignes.append(f"DELETE FROM gga_points WHERE id IN (SELECT id FROM gga_points WHERE session_id = {sid}"
                      f" ORDER BY id DESC LIMIT 3);")
    scripts.append(lignes)
    lignes = []
    liste = ','.join(map(str, s))
    for k in range(60):  # purges en lot sur toutes ces sessions
        lignes.append(f"DELETE FROM gga_points WHERE session_id IN ({liste}) AND id % 11 = {k % 11};")
    scripts.append(lignes)
    u = urllib.parse.urlsplit(base_url)
    erreurs = []

    def jouer(i, lignes):
        f = racine / f'concurrence-{i}.sql'
        f.write_text('\n'.join(lignes) + '\n')
        r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-h', u.hostname, '-p', str(u.port),
                            '-U', u.username, '-d', DB, '-f', str(f)], capture_output=True, timeout=600)
        if r.returncode != 0 or b'ERROR' in r.stderr:
            erreurs.append(r.stderr.decode(errors='replace')[:400])

    fils = [threading.Thread(target=jouer, args=(i, l)) for i, l in enumerate(scripts)]
    for t in fils:
        t.start()
    for t in fils:
        t.join()
    return erreurs


def suppressions_croisees(base_url):
    """Purge par l'âge et effacement des données de rovers, en même temps, sur les mêmes points rangés
    en ordre inverse des sessions : sans la migration 0187, interblocage à chaque passage."""
    ids = '(SELECT id FROM sessions WHERE caster_id < 0 ORDER BY id OFFSET 20 LIMIT 200)'
    u = urllib.parse.urlsplit(base_url)
    erreurs = []

    def supprimer(sql):
        r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-v', 'ON_ERROR_STOP=1', '-h', u.hostname, '-p', str(u.port),
                            '-U', u.username, '-d', DB, '-c', sql], capture_output=True, timeout=120)
        if r.returncode != 0:
            erreurs.append(r.stderr.decode(errors='replace')[:400])

    for _ in range(3):
        psql_long(base_url, "INSERT INTO gga_points (session_id, at, lat, lon) SELECT s.id, now() - interval '40 days', 45, 2"
                  f" FROM {ids} s, generate_series(1, 150) g ORDER BY s.id DESC, g")
        psql_long(base_url, "ANALYZE gga_points")
        fils = [threading.Thread(target=supprimer, args=(sql,)) for sql in (
            "DELETE FROM gga_points WHERE at < now() - make_interval(hours => 720)",
            "SET enable_seqscan = off; SET enable_bitmapscan = off;"
            f" DELETE FROM gga_points WHERE session_id IN {ids}")]
        for t in fils:
            t.start()
        for t in fils:
            t.join()
    return erreurs


def jouer(args, base_url, racine):
    req = Requetes(args.cc)
    verifier('gga_cases' in req.nouvelle and 'gga_points' not in req.nouvelle, 'carte seule lue dans gga_cases')
    verifier('gga_cases' in req.servie and 'gga_points' in req.ancienne, 'requête servie sur gga_cases, oracle sur les points')
    # Base migrée SANS la 0181, remplie, puis migrée par le hub : la migration remplit gga_cases.
    sans = racine / 'migrations-sans-0181'
    shutil.copytree(donnees_hub.migrations(), sans)
    (sans / '0181_gga_cases.sql').unlink()
    base_densite.migrer(args.c, base_url, DB, {'MH_MIGRATIONS_DIR': str(sans)})
    base_densite.remplir(base_url, DB, 3000)
    n = rc.semer(lambda sql: socle.psql(base_url, DB, sql))
    print(f'points en limite de case : {n}', flush=True)
    verifier(psql_long(base_url, "SELECT to_regclass('gga_cases') IS NULL") == 't', 'avant la 0181 : pas de gga_cases')
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'TZ': 'UTC'})
    try:
        verifier(h.attendre(), 'le hub démarre (migration 0181 sur une base remplie)')
        controler(base_url, req, 'migration (remplissage)')
        psql_long(base_url, "DELETE FROM gga_points WHERE at < now() - interval '12 days'")
        controler(base_url, req, 'purge par l\'âge')
        psql_long(base_url, "DELETE FROM gga_points WHERE session_id IN (SELECT id FROM sessions WHERE abs(caster_id) % 9 = 4)")
        controler(base_url, req, 'effacement de sessions')
        psql_long(base_url, "DELETE FROM gga_points WHERE id % 3 = 0")
        controler(base_url, req, 'suppression d\'une partie des points')
        psql_long(base_url, "UPDATE gga_points SET lat = lat + 0.05 WHERE id % 5 = 1")
        psql_long(base_url, "UPDATE gga_points SET session_id = session_id + 1 WHERE id % 13 = 2 AND session_id IN"
                  " (SELECT id FROM sessions WHERE caster_id BETWEEN -2999 AND -2)")
        controler(base_url, req, 'modification de positions et de sessions')
        psql_long(base_url, "INSERT INTO gga_points (session_id, at, lat, lon) SELECT session_id, at, lat + 0.1, lon"
                  " FROM gga_points WHERE id % 4 = 0 UNION ALL SELECT session_id, at, lat, lon FROM gga_points WHERE id % 6 = 0")
        controler(base_url, req, 'ajouts en lot (cases nouvelles et déjà là)')
        erreurs = suppressions_croisees(base_url)
        verifier(not erreurs, 'purge et effacement simultanés sans interblocage (0187)' + (' : ' + erreurs[0] if erreurs else ''))
        controler(base_url, req, 'purge et effacement simultanés')
        erreurs = concurrence(base_url, racine)
        verifier(not erreurs, 'écritures concurrentes sans erreur ni interblocage' + (' : ' + erreurs[0] if erreurs else ''))
        controler(base_url, req, 'écritures concurrentes')
        # Le hub sert la carte de gga_cases : même carte que l'ancien calcul.
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.23')
        jeton = js['token'] if st == 200 and js else ''
        verifier(bool(jeton), 'connexion de l\'administrateur')
        for qs, p in [('days=30', ['30::int4', 'NULL']), ('days=30&mountpoint=DENS03', ['30::int4', "'DENS03'"])]:
            st, brut = requete(h.port, 'GET', '/api/v1/rovers/stats?' + qs + '&part=heatmap', jeton=jeton)
            ref = json.loads(psql_long(base_url, rc.sub(req.ancienne, p)))
            if brut != ref:
                print(f'  servi : {st} {json.dumps(brut)[:300]}\n  attendu : {json.dumps(ref)[:300]}')
            verifier(st == 200 and brut == ref and len(ref['heatmap']) > 2,
                     f'GET rovers/stats?{qs}&part=heatmap : même carte que l\'ancien calcul ({len(ref["heatmap"])} cases)')
        psql_long(base_url, "TRUNCATE gga_points")
        verifier(psql_long(base_url, "SELECT count(*) FROM gga_cases") == '0', 'vidage : gga_cases vide')
        controler(base_url, req, 'vidage')
    finally:
        code = h.arreter()
    verifier(code == 0, 'le hub s\'arrête proprement')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice-san')
    ap.add_argument('--cc', default=shutil.which('gcc-14') or 'cc', help='préprocesseur C')
    args = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(tempfile.mkdtemp(prefix='essai-densite-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if not ECHECS:
            shutil.rmtree(racine, ignore_errors=True)
    if ECHECS:
        print(f'{len(ECHECS)} échec(s) ; journaux dans {racine}')
        sys.exit(1)
    print('essai_densite : tout est bon')


if __name__ == '__main__':
    main()
