#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Cumuls du trafic (migration 0186) : mêmes réponses, au bit près, que les requêtes d'avant sur
chaque ligne de `traffic` (docs/hub-c/vigie-vitesse-criteres.md).

Base jetable migrée SANS la 0186, remplie de trafic (12 points de montage, 3 jours par minute, plus
des minutes en limite d'heure et de jour, des valeurs nulles et très grandes), puis migrée par le
hub : la migration doit remplir les cumuls avec le trafic déjà là. Puis, après chaque écriture de
`traffic`, on vérifie :

  1. traffic_minutes et traffic_heures sont exactement les sommes de `traffic` par minute et par
     (heure UTC, point de montage) : ni ligne en trop (rien n'est gardé après la dernière ligne
     résumée), ni ligne manquante, ni somme fausse ;
  2. GET /api/v1/stats/network (requête du Rust, SQL_STATS_NETWORK, et celle du hub C sur les
     cumuls), /stats/network/concurrent et /stats/network/peaks sans point de montage (requête
     d'avant et requête sur les cumuls) rendent le même texte JSON, dans la même transaction, pour
     plusieurs fenêtres.

Écritures : relève comme le hub (INSERT … ON CONFLICT DO UPDATE, ligne par ligne, et en lot avec des
lignes nouvelles et déjà là dans la même instruction), purge par l'âge, effacement d'un point de
montage, modifications (valeurs, plus grand clients_max qui baisse, ligne déplacée d'heure),
écritures concurrentes (5 clients à la fois sur les mêmes minutes), vidage (TRUNCATE). Enfin le hub
(assainisseurs) sert les trois routes : mêmes réponses que les requêtes d'avant.

Lancé par « make essai-trafic-cumuls » sous tools/base_jetable.sh. Rien ne sort de la machine.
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
DB = 'essai_trafic_cumuls'
ECHECS = []
HEURES = ['1', '2', '5', '24', '49', '72', '2160']
SIMULT = [['1', '1'], ['24', '5'], ['24', '1'], ['72', '60'], ['2160', '60']]
JOURS = ['1', '2', '3', '7', '90']
MINUTES = ("SELECT minute, sum(rx_bytes), sum(tx_bytes), sum(clients_max)::bigint, count(*)"
           " FROM traffic GROUP BY 1")
PAR_HEURE = ("SELECT date_trunc('hour', minute, 'UTC'), mountpoint, sum(tx_bytes), max(clients_max),"
             " count(*) FROM traffic GROUP BY 1, 2")
RELEVE = ("INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max) VALUES {}"
          " ON CONFLICT (minute, mountpoint) DO UPDATE SET rx_bytes = traffic.rx_bytes + EXCLUDED.rx_bytes,"
          " tx_bytes = traffic.tx_bytes + EXCLUDED.tx_bytes,"
          " clients_max = GREATEST(traffic.clients_max, EXCLUDED.clients_max)")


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


def comparer(base_url, quoi, avant, apres, pa, pb):
    """Les deux requêtes dans la même transaction (heure UTC, comme le hub) : même texte."""
    sql = ("BEGIN; SET LOCAL TimeZone TO 'UTC';"
           ' CREATE TEMP TABLE essai_a AS SELECT (' + rc.sub(avant, pa) + ')::text AS j;'
           ' CREATE TEMP TABLE essai_b AS SELECT (' + rc.sub(apres, pb) + ')::text AS j;'
           ' SELECT (a.j = b.j)::text || chr(10) || length(a.j) FROM essai_a a, essai_b b; ROLLBACK;')
    egal, _, n = psql_long(base_url, sql).partition('\n')
    verifier(egal == 'true', f'{quoi} : même texte JSON ({", ".join(pa)} ; {n} octets)')


class Requetes:
    def __init__(self, cc):
        self.reseau, self.cumuls = rc.macros(cc, 'src/routes_stats.c', ['SQL_STATS_NETWORK', 'SQL_STATS_NETWORK_CUMULS'])
        self.simult, self.simult_c, self.pics, self.pics_c = rc.macros(
            cc, 'src/donnees_simultanes.c', ['SQL_SIMULT', 'SQL_SIMULT_RESEAU', 'SQL_PICS', 'SQL_PICS_RESEAU'])


def controler(base_url, req, etape, routes=True):
    """Invariant des cumuls, puis requêtes d'avant et requêtes sur les cumuls, après `etape`."""
    r = psql_long(base_url,
                  f"SELECT (SELECT count(*) FROM ({MINUTES} EXCEPT SELECT * FROM traffic_minutes) a) || ' ' ||"
                  f" (SELECT count(*) FROM (SELECT * FROM traffic_minutes EXCEPT {MINUTES}) b) || ' ' ||"
                  f" (SELECT count(*) FROM ({PAR_HEURE} EXCEPT SELECT * FROM traffic_heures) c) || ' ' ||"
                  f" (SELECT count(*) FROM (SELECT * FROM traffic_heures EXCEPT {PAR_HEURE}) d) || ' ' ||"
                  " (SELECT count(*) FROM traffic_minutes) || ' ' || (SELECT count(*) FROM traffic_heures) || ' ' ||"
                  " (SELECT count(*) FROM traffic)")
    m1, m2, h1, h2, nm, nh, nt = r.split()
    verifier(m1 == m2 == h1 == h2 == '0', f'{etape} : cumuls = sommes de traffic ({nt} lignes ; {nm} minutes,'
             f' {nh} heures ; écarts {m1}/{m2}/{h1}/{h2})')
    if not routes:
        return
    for h in HEURES:
        comparer(base_url, f'{etape} : stats/network (Rust / cumuls)', req.reseau, req.cumuls,
                 [f'{h}::int4'], [f'{h}::int4'])
    for h, pas in SIMULT:
        comparer(base_url, f'{etape} : stats/network/concurrent (lignes / cumuls)', req.simult, req.simult_c,
                 [f'{h}::int4', f'{pas}::int8', 'NULL::text'], [f'{h}::int4', f'{pas}::int8'])
    for j in JOURS:
        comparer(base_url, f'{etape} : stats/network/peaks (lignes / cumuls)', req.pics, req.pics_c,
                 [f'{j}::int4', 'NULL::text'], [f'{j}::int4'])


def semer(base_url):
    """3 jours par minute sur 12 points de montage (valeurs variées, minutes manquantes), plus des
    minutes en limite d'heure et de jour, des valeurs nulles et très grandes."""
    psql_long(base_url, """
        SELECT setseed(0.186);
        INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)
        SELECT m, 'TC' || lpad(b::text, 2, '0'), (random() * 50000)::bigint, (random() * 900000)::bigint,
               CASE WHEN random() < 0.2 THEN 0 ELSE (random() * 40)::int END
          FROM generate_series(date_trunc('minute', now()) - interval '3 days', date_trunc('minute', now()),
                               interval '1 minute') m,
               generate_series(1, 12) b
         WHERE random() > 0.1;
        INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)
        SELECT date_trunc('hour', now()) - make_interval(hours => k) + make_interval(secs => s), 'LIMITE',
               k * 1000 + s, 4611686018427387 + k, k % 5
          FROM generate_series(0, 80) k, unnest(ARRAY[-60, 0, 60]) s
        ON CONFLICT DO NOTHING;
        INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)
        SELECT date_trunc('minute', now()) - interval '200 days', 'ANCIENNE', 1, 1, 1;
        ANALYZE traffic;""")
    return psql_long(base_url, 'SELECT count(*) FROM traffic')


def concurrence(base_url, racine):
    """5 clients à la fois sur les mêmes minutes : relèves ligne à ligne (nouvelles et déjà là),
    purges et modifications ; rend les erreurs vues."""
    scripts = []
    for w in range(3):
        lignes = []
        for k in range(300):
            mn = f"date_trunc('minute', now()) - make_interval(mins => {k % 25})"
            lignes.append(RELEVE.format(f"({mn}, 'TC{1 + (k + w) % 14:02d}', {k}, {k * 3}, {(k * 7 + w) % 50})") + ';')
        scripts.append(lignes)
    scripts.append([f"DELETE FROM traffic WHERE mountpoint = 'TC{1 + k % 12:02d}' AND minute >= date_trunc('minute', now())"
                    f" - make_interval(mins => {k % 25}) AND minute < date_trunc('minute', now()) - make_interval(mins => {k % 25 - 1});"
                    for k in range(150)])
    scripts.append([f"UPDATE traffic SET clients_max = clients_max / 2, tx_bytes = tx_bytes + 1 WHERE mountpoint = 'TC{1 + k % 12:02d}'"
                    f" AND minute > date_trunc('minute', now()) - interval '30 minutes';" for k in range(100)])
    u = urllib.parse.urlsplit(base_url)
    erreurs = []

    def jouer(i, lignes):
        f = racine / f'concurrence-{i}.sql'
        f.write_text('\n'.join(lignes) + '\n')
        r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-h', u.hostname, '-p', str(u.port),
                            '-U', u.username, '-d', DB, '-f', str(f)], capture_output=True, timeout=600)
        if r.returncode != 0 or b'ERROR' in r.stderr:
            erreurs.append(r.stderr.decode(errors='replace')[:400])

    fils = [threading.Thread(target=jouer, args=(i, x)) for i, x in enumerate(scripts)]
    for t in fils:
        t.start()
    for t in fils:
        t.join()
    return erreurs


def routes(base_url, req, h):
    """Le hub sert les trois routes : mêmes réponses que les requêtes d'avant (heure UTC)."""
    st, js = login(h.port, 'admin', ADMIN, '198.51.100.24')
    jeton = js['token'] if st == 200 and js else ''
    verifier(bool(jeton), 'connexion de l\'administrateur')
    cas = [(f'/api/v1/stats/network?hours={x}', req.reseau, [f'{x}::int4']) for x in ('24', '72')]
    cas += [('/api/v1/stats/network/concurrent?hours=24', req.simult, None),
            ('/api/v1/stats/network/peaks?days=7', req.pics, ['7::int4', 'NULL::text'])]
    for chemin, sql, p in cas:
        st, brut = requete(h.port, 'GET', chemin, jeton=jeton)
        pas = brut.get('step_min', 1) if isinstance(brut, dict) else 1  # pas choisi par le hub
        if p is None:
            p = ['24::int4', f'{int(pas)}::int8', 'NULL::text']
        ref = json.loads(psql_long(base_url, "SET TimeZone TO 'UTC'; SELECT (" + rc.sub(sql, p) + ")::text"))
        if 'concurrent' in chemin:
            ref = {'hours': 24, 'step_min': pas, 'mountpoint': None, **ref}
        elif 'peaks' in chemin:
            ref = {'days': 7, 'mountpoint': None, 'peaks': ref}
        if brut != ref:
            print(f'  servi : {st} {json.dumps(brut)[:300]}\n  attendu : {json.dumps(ref)[:300]}')
        verifier(st == 200 and brut == ref, f'GET {chemin} : même réponse que la requête d\'avant')


def jouer(args, base_url, racine):
    req = Requetes(args.cc)
    verifier('traffic_minutes' in req.cumuls and 'traffic_heures' in req.cumuls, 'stats/network lue dans les cumuls')
    verifier('traffic_minutes' in req.simult_c and 'traffic_minutes' in req.pics_c and 'FROM traffic ' not in req.pics_c,
             'concurrent et peaks du réseau lus dans les cumuls')
    sans = racine / 'migrations-sans-0186'
    shutil.copytree(donnees_hub.migrations(), sans)
    (sans / '0186_trafic_cumuls.sql').unlink()
    base_densite.migrer(args.c, base_url, DB, {'MH_MIGRATIONS_DIR': str(sans)})
    print(f'trafic semé : {semer(base_url)} lignes', flush=True)
    verifier(psql_long(base_url, "SELECT to_regclass('traffic_minutes') IS NULL") == 't', 'avant la 0186 : pas de cumuls')
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'TZ': 'UTC'})
    try:
        verifier(h.attendre(), 'le hub démarre (migration 0186 sur une base remplie)')
        controler(base_url, req, 'migration (remplissage)')
        for k in range(40):  # relève ligne à ligne, comme le hub : lignes nouvelles et déjà là
            mn = f"date_trunc('minute', now()) - make_interval(mins => {k % 7})"
            psql_long(base_url, RELEVE.format(f"({mn}, 'TC{1 + k % 13:02d}', {k}, {k * 11}, {k % 9})"))
        controler(base_url, req, 'relève ligne à ligne')
        psql_long(base_url, RELEVE.format(', '.join(
            f"(date_trunc('minute', now()) - make_interval(mins => {k % 2}), 'TC{1 + k % 15:02d}', 5, {7 + k}, {60 + k})"
            for k in range(30))))
        controler(base_url, req, 'relève en lot (lignes nouvelles et déjà là)')
        psql_long(base_url, "DELETE FROM traffic WHERE minute < now() - interval '2 days 5 hours 30 minutes'")
        controler(base_url, req, 'purge par l\'âge')
        psql_long(base_url, "DELETE FROM traffic WHERE mountpoint = 'TC04'")
        controler(base_url, req, 'effacement d\'un point de montage')
        psql_long(base_url, "UPDATE traffic SET clients_max = 0, tx_bytes = tx_bytes / 3 WHERE mountpoint = 'TC05'"
                  " AND minute > now() - interval '30 hours'")
        psql_long(base_url, "UPDATE traffic SET minute = minute + interval '30 minutes' WHERE mountpoint = 'LIMITE'"
                  " AND extract(minute FROM minute) = 59")
        psql_long(base_url, "UPDATE traffic SET rx_bytes = rx_bytes + 1 WHERE extract(minute FROM minute)::int % 7 = 0 AND"
                  " mountpoint IN ('TC06', 'TC07') AND random() < 0.3")
        controler(base_url, req, 'modifications (plus grand qui baisse, lignes déplacées d\'heure)')
        # Octets proches de la limite d'un BIGINT sur deux points de montage à la même minute : l'écriture
        # du trafic ne doit pas échouer (sommes des cumuls en NUMERIC, comme sum() sur traffic). Valeurs
        # différentes : deux ex æquo n'ont pas d'ordre garanti dans top_mountpoints (Rust comme C).
        grand = 9223372036854775807
        psql_long(base_url, "INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes) VALUES"
                  f" (date_trunc('minute', now()) - interval '3 hours', 'GRAND1', {grand}, {grand}),"
                  f" (date_trunc('minute', now()) - interval '3 hours', 'GRAND2', {grand - 1}, {grand - 1})")
        mn = "date_trunc('minute', now()) - interval '3 hours'"
        r = psql_long(base_url, f"SELECT (SELECT tx_bytes FROM traffic_minutes WHERE minute = {mn}) ="
                      f" (SELECT sum(tx_bytes) FROM traffic WHERE minute = {mn}) AND"
                      f" (SELECT tx_bytes FROM traffic_minutes WHERE minute = {mn}) >= {2 * grand - 1}")
        verifier(r == 't', 'octets au-delà d\'un BIGINT : écriture acceptée, cumul égal à sum()')
        controler(base_url, req, 'octets au-delà d\'un BIGINT')
        # Retirées ensuite : au-delà d'un BIGINT, le texte JSON servi par le hub (lu par jansson) ne peut
        # plus égaler celui de la base, avant comme après les cumuls ; ce n'est pas l'objet de cet essai.
        psql_long(base_url, "DELETE FROM traffic WHERE mountpoint IN ('GRAND1', 'GRAND2')")
        controler(base_url, req, 'retrait des octets au-delà d\'un BIGINT')
        erreurs = concurrence(base_url, racine)
        verifier(not erreurs, 'écritures concurrentes sans erreur ni interblocage' + (' : ' + erreurs[0] if erreurs else ''))
        controler(base_url, req, 'écritures concurrentes')
        routes(base_url, req, h)
        psql_long(base_url, 'TRUNCATE traffic')
        verifier(psql_long(base_url, 'SELECT (SELECT count(*) FROM traffic_minutes) + (SELECT count(*) FROM traffic_heures)')
                 == '0', 'vidage : cumuls vides')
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
    racine = Path(tempfile.mkdtemp(prefix='essai-trafic-cumuls-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if not ECHECS:
            shutil.rmtree(racine, ignore_errors=True)
    if ECHECS:
        print(f'{len(ECHECS)} échec(s) ; journaux dans {racine}')
        sys.exit(1)
    print('essai_trafic_cumuls : tout est bon')


if __name__ == '__main__':
    main()
