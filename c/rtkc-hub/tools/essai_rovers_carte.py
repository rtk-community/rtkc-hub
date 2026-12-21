#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Requêtes récrites pour la vitesse : même résultat, au bit près, que les anciennes.

  1. GET /api/v1/rovers/stats : SQL_ROVERS_STATS_CARTE (écrite à la construction,
     src/rovers_carte_sql.h) contre SQL_ROVERS_STATS, texte du hub Rust (l'oracle) ;
  2. la carte de chaleur de rovers/stats?hours=&max_km= (SQL_FIXE_C, src/donnees_fixe.c) contre
     l'ancienne forme (figée ci-dessous, celle de main avant la récriture) ;
  3. GET /api/v1/stats/availability (SQL_DISPO, src/donnees_dispo.c) contre l'ancienne forme
     (figée ci-dessous) ;
  4. la lecture en deux temps de rovers/stats (part=summary, part=heatmap, propres au hub C) : le
     résumé et la carte seule redonnent la réponse entière.

Les deux requêtes de chaque paire tournent dans la même transaction (même now()) sur une base
jetable semée de points GGA pile sur les limites de case (x,x5 en décimal), à un écart de
flottant (nextafter) et à quelques 1e-10 de part et d'autre, près de zéro (-0.0, sous-normaux),
au-delà de 1000, NaN et infinis, et de relevés de disponibilité variés (bases sans pays, base
inconnue, relevés nuls) : le texte JSON rendu par PostgreSQL doit être identique, octet pour
octet. Les textes des requêtes du hub C sont pris dans les sources (préprocesseur C), ceux du
Rust dans src/sql_rust.h. Puis le hub C (assainisseurs) sert les trois routes : mêmes réponses
que les anciennes requêtes.

Lancé par « make essai-rovers-carte » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import math
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from decimal import Decimal
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

ICI = Path(__file__).resolve().parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_rovers_carte'
ECHECS = []

# Anciennes formes (main avant la récriture), figées : l'oracle des requêtes propres au hub C.
FIXE_CARTE_AVANT = (
    "SELECT json_build_object('heatmap', COALESCE((SELECT json_agg(c) FROM ("
    " SELECT round(g.lat::numeric, 1) AS lat, round(g.lon::numeric, 1) AS lon, count(DISTINCT g.session_id) AS sessions"
    " FROM gga_points g WHERE g.session_id IN (SELECT id FROM rs)"
    " AND ($3::float8 IS NULL OR g.at > now() - make_interval(secs => $3)) GROUP BY 1, 2"
    " HAVING count(DISTINCT g.session_id) >= 3) c), '[]'::json))")
DISPO_AVANT = (
    "WITH a AS (SELECT x.slot, x.mountpoint, x.polls, x.up_polls, b.country"
    "             FROM base_activity_15min x LEFT JOIN bases b ON b.mountpoint = x.mountpoint"
    "            WHERE x.slot > now() - make_interval(secs => $1)"
    "              AND ($3::text IS NULL OR x.mountpoint = $3) AND ($4::text IS NULL OR b.country = $4))"
    " SELECT json_build_object("
    "  'pct', (SELECT round(100.0 * sum(up_polls) / NULLIF(sum(polls), 0), 2)::float8 FROM a),"
    "  'polls', (SELECT COALESCE(sum(polls), 0)::bigint FROM a),"
    "  'slots', COALESCE((SELECT json_agg(json_build_object('at',"
    "        to_char(s.at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'active', s.active,"
    "        'total', s.total, 'pct', s.pct) ORDER BY s.at) FROM ("
    "      SELECT to_timestamp(floor(extract(epoch FROM slot)::float8 / $2) * $2) AS at,"
    "             count(DISTINCT mountpoint) FILTER (WHERE up_polls > 0) AS active,"
    "             count(DISTINCT mountpoint) AS total,"
    "             round(100.0 * sum(up_polls) / NULLIF(sum(polls), 0), 2)::float8 AS pct"
    "        FROM a GROUP BY 1) s), '[]'::json),"
    "  'by_country', COALESCE((SELECT json_agg(json_build_object('country', k.country, 'bases', k.bases,"
    "        'pct', k.pct) ORDER BY k.country NULLS LAST) FROM ("
    "      SELECT country, count(DISTINCT mountpoint) AS bases,"
    "             round(100.0 * sum(up_polls) / NULLIF(sum(polls), 0), 2)::float8 AS pct"
    "        FROM a GROUP BY country) k), '[]'::json))")


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def chaines_c(texte):
    """Concaténation des littéraux de chaîne C du texte (échappements \\" \\\\ \\n \\t)."""
    out = []
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', texte):
        out.append(re.sub(r'\\(.)', lambda e: {'n': '\n', 't': '\t'}.get(e.group(1), e.group(1)), m.group(1)))
    return ''.join(out)


def macros(cc, source, noms):
    """Valeur (texte SQL) des macros `noms` de `source`, par le préprocesseur."""
    with tempfile.TemporaryDirectory() as d:
        f = Path(d) / 'essai.c'
        f.write_text(f'#include "{ICI / source}"\n' +
                     ''.join(f'const char *essai_{i} = {n};\n' for i, n in enumerate(noms)))
        r = subprocess.run([cc, '-std=c23', '-D_POSIX_C_SOURCE=200809L', '-E', '-P', '-I', str(ICI / 'src'),
                            '-I', str(ICI / 'include'), '-I', str(ICI / '../../c_port/include'),
                            '-I', str(ICI / 'build/gen'), '-isystem', '/usr/include/postgresql', str(f)],
                           capture_output=True, text=True, check=True)
    res = []
    for i in range(len(noms)):
        m = re.search(r'const char \*essai_%d = (.*?);\n' % i, r.stdout, re.S)
        res.append(chaines_c(m.group(1)))
    return res


def tableau_c(chemin, nom):
    """Texte d'un tableau d'octets « static const char NOM[] = {0x..} » (zéro final retiré)."""
    t = chemin.read_text()
    i = t.index(f'static const char {nom}[]')
    j = t.index('};', i)
    b = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', t[i:j]))
    assert b.endswith(b'\0')
    return b[:-1].decode()


def litteral(x):
    """Flottant en littéral SQL exact (repr : aller-retour exact ; NaN, infinis, -0)."""
    if math.isnan(x):
        return "'NaN'::float8"
    if math.isinf(x):
        return "'Infinity'::float8" if x > 0 else "'-Infinity'::float8"
    return f"'{x!r}'::float8"


def suivant(x, sens):
    """Flottant voisin de x (nextafter, sans math.nextafter pour rester compatible)."""
    if x == 0:
        return math.copysign(5e-324, sens)
    i = struct.unpack('<q', struct.pack('<d', x))[0]
    i += 1 if (x > 0) == (sens > 0) else -1
    return struct.unpack('<d', struct.pack('<q', i))[0]


def valeurs_limites():
    v = [0.0, -0.0, 5e-324, -5e-324, 1e-300, -1e-300, 0.05, -0.05, 999.95, -999.95, 999.9500001,
         1000.0, 1000.04, 1000.05, -1000.05, 123456789.05, 1e15 + 0.25, 1e20, -1e20, 1e300,
         float('nan'), float('inf'), float('-inf')]
    bornes = [(k + 0.5) / 10 for k in range(-25, 25)] + [45.05, -45.05, 2.35, -2.35, 4.85, 179.95, -179.95,
                                                          89.95, -89.95, 47.25, 0.15, 1.15, 10.05, 100.05]
    for b in bornes:
        b = float(repr(b))  # même double que le littéral décimal
        v += [b, suivant(b, 1), suivant(b, -1), suivant(suivant(b, 1), 1), b + 1e-10, b - 1e-10, b + 5e-11,
              b - 5e-11, b + 1.01e-10, b - 0.99e-10, b + 3e-9, b - 3e-9]
    for k in range(-30, 31, 7):  # près des entiers de 10·x
        e = k / 10
        v += [suivant(e, 1), suivant(e, -1), e + 1e-12, e - 1e-12]
    return v


def semer(q):
    q("INSERT INTO bases (mountpoint, origin, country, lat, lon) VALUES"
      " ('B1', 'local', 'FR', 45.1, 4.8), ('B2', 'proxy', 'FR', 45.2, 4.9), ('B3', 'proxy', 'BE', 50.8, 4.3),"
      " ('B4', 'proxy', '', 46.0, 6.0), ('B5', 'local', 'CH', 46.2, 6.1)")
    lim = valeurs_limites()
    sessions = []
    for i in range(48):
        mp = f'B{1 + i % 5}'
        virt = "'VIRT1'" if i % 7 == 0 else 'NULL'
        sessions.append(f"({9000 + i}, 'client', '{mp}', {virt}, '198.51.100.{i}', 5000, 'essai',"
                        f" now() - interval '50 minutes' - make_interval(mins => {i}),"
                        f" now() - interval '10 minutes', now() - interval '10 minutes', {i % 60})")
    q("INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, ip, port, user_agent, started_at,"
      " last_seen_at, ended_at, distance_km) VALUES " + ', '.join(sessions))
    q("INSERT INTO rover_sessions (session_id, dominant_class, software, ttff_s, time_fix_s, time_float_s,"
      " time_dgnss_s, time_single_s, fix_losses, gga_count)"
      " SELECT id, 'statique', 'logiciel', 12.5, 600, 60, 5, 1, 1, 100 FROM sessions WHERE caster_id >= 9000")
    ids = [int(x) for x in q("SELECT id FROM sessions WHERE caster_id >= 9000 ORDER BY caster_id").split()]
    pts = []
    for n, sid in enumerate(ids):
        for j, x in enumerate(lim):
            if (n * 7 + j * 3) % 11 < 4:  # sous-ensemble : cases à 0, 1, 2, 3… sessions
                pts.append((sid, x, lim[(j * 5 + n) % len(lim)]))
                pts.append((sid, 45.0 + (n % 3) * 0.1, x))
        for k in range(30):  # trajet propre à la session (cases souvent seules)
            pts.append((sid, 44.0 + n * 0.031 + k * 0.0049, 3.0 + k * 0.0101))
    for i in range(0, len(pts), 400):
        q("INSERT INTO gga_points (session_id, at, lat, lon) VALUES " + ', '.join(
            f"({s}, now() - interval '20 minutes', {litteral(a)}, {litteral(b)})" for s, a, b in pts[i:i + 400]))
    # Disponibilité : 3 jours de quarts d'heure + un jour ancien, relevés variés, base inconnue.
    q("INSERT INTO base_activity_15min (slot, mountpoint, polls, up_polls)"
      " SELECT s, m, p, CASE WHEN (h % 7) = 0 THEN 0 WHEN (h % 5) = 0 THEN p / 2 ELSE p END"
      "   FROM (SELECT s, m, (extract(epoch FROM s)::bigint / 900 + length(m)) AS h,"
      "                CASE WHEN (extract(epoch FROM s)::bigint / 900) % 13 = 0 THEN 0"
      "                     ELSE 1 + (extract(epoch FROM s)::bigint / 900 + ascii(right(m, 1))) % 15 END AS p"
      "           FROM generate_series(date_trunc('hour', now()) - interval '3 days' + interval '7 minutes',"
      "                                date_trunc('hour', now()) - interval '1 hour', interval '15 minutes') s,"
      "                unnest(ARRAY['B1','B2','B3','B4','B5','INCONNUE']) m"
      "          UNION ALL SELECT date_trunc('hour', now()) - interval '20 days' + make_interval(mins => 15 * k),"
      "                           'B2', 0, 1 FROM generate_series(0, 50) k) x")
    q('ANALYZE')
    return len(pts)


def sub(sql, params):
    for i in range(len(params), 0, -1):
        sql = sql.replace(f'${i}', params[i - 1])
    return sql


def comparer(base_url, quoi, avant, apres, params):
    """Les deux requêtes dans la même transaction : texte rendu identique. Rend le JSON."""
    sql = ('BEGIN; CREATE TEMP TABLE essai_a AS SELECT (' + sub(avant, params) + ')::text AS j;'
           ' CREATE TEMP TABLE essai_b AS SELECT (' + sub(apres, params) + ')::text AS j;'
           ' SELECT (a.j = b.j)::text || chr(10) || a.j FROM essai_a a, essai_b b; ROLLBACK;')
    r = socle.psql(base_url, DB, sql)
    egal, _, texte = r.partition('\n')
    verifier(egal == 'true', f'{quoi} : même texte JSON que l\'ancienne requête ({", ".join(params)})')
    return json.loads(texte, parse_float=Decimal) if texte else None


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    rust = tableau_c(ICI / 'src/sql_rust.h', 'SQL_ROVERS_STATS')
    carte = tableau_c(ICI / 'build/gen/rovers_stats_carte.h', 'SQL_ROVERS_STATS_CARTE')
    fixe_rs, fixe_c = macros(args.cc, 'src/donnees_fixe.c', ['FIXE_RS', 'SQL_FIXE_C'])
    (dispo,) = macros(args.cc, 'src/donnees_dispo.c', ['SQL_DISPO'])
    verifier(rust != carte and 'count(DISTINCT g.session_id)' not in carte, 'requête de rovers/stats récrite')
    verifier('count(DISTINCT g.session_id)' not in fixe_c and dispo != DISPO_AVANT, 'formes du hub C récrites')
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'TZ': 'UTC'})
    try:
        verifier(h.attendre(), 'le hub démarre (migrations)')
        n = semer(q)
        print(f'semis : {n} points GGA', flush=True)
        # 1. rovers/stats : contre le texte du Rust.
        cas_carte = None
        for p in [['7::int4', 'NULL'], ['1::int4', 'NULL'], ['30::int4', 'NULL'], ['7::int4', "'B1'"],
                  ['7::int4', "'VIRT1'"], ['7::int4', "'B4'"], ['7::int4', "'AUCUNE'"]]:
            js = comparer(base_url, 'rovers/stats', rust, carte, p)
            if p[1] == 'NULL' and js:
                cas_carte = js['heatmap']
        verifier(cas_carte is not None and len(cas_carte) > 100, f'carte de chaleur fournie ({len(cas_carte or [])} cases)')
        if cas_carte:
            def hors(v):
                return isinstance(v, str) or abs(Decimal(str(v))) >= 1000
            lim = [c for c in cas_carte if hors(c['lat']) or hors(c['lon'])]
            verifier(any(c['sessions'] == 3 for c in cas_carte), 'des cases au seuil (3 sessions)')
            verifier(len(lim) > 0, f'des cases hors du calcul flottant (|x| ≥ 1000, NaN, infini) : {len(lim)}')
            ordre = [(Decimal(str(c['lat'])), Decimal(str(c['lon']))) for c in cas_carte
                     if not isinstance(c['lat'], str) and not isinstance(c['lon'], str)]
            verifier(ordre == sorted(ordre), 'cases par (lat, lon) croissants')
        # 2. carte de rovers/stats?hours=&max_km= : contre l'ancienne forme.
        for p in [['7::int4', 'NULL', 'NULL::float8', 'NULL::float8'], ['7::int4', 'NULL', '3600::float8', 'NULL::float8'],
                  ['7::int4', 'NULL', '86400::float8', '30::float8'], ['7::int4', "'B2'", '86400::float8', 'NULL::float8'],
                  ['7::int4', 'NULL', '600::float8', 'NULL::float8']]:
            comparer(base_url, 'rovers/stats?hours (carte)', fixe_rs + FIXE_CARTE_AVANT, fixe_c, p)
        # 3. disponibilité : contre l'ancienne forme.
        for p in [['2592000::float8', '86400::float8', 'NULL', 'NULL'], ['86400::float8', '900::float8', 'NULL', 'NULL'],
                  ['259200::float8', '3600::float8', 'NULL', 'NULL'], ['2592000::float8', '86400::float8', "'B2'", 'NULL'],
                  ['2592000::float8', '86400::float8', 'NULL', "'FR'"], ['2592000::float8', '86400::float8', "'INCONNUE'", 'NULL'],
                  ['2592000::float8', '86400::float8', 'NULL', "'XX'"], ['3600::float8', '900::float8', "'B4'", 'NULL']]:
            comparer(base_url, 'stats/availability', DISPO_AVANT, dispo, p)
        # 4. Le hub sert bien ces requêtes (réponses comparées aux anciennes requêtes, lancées juste après :
        # sessions closes et relevés loin des bords de fenêtre, rien ne dépend de l'instant).
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.23')
        jeton = js['token'] if st == 200 and js else ''
        verifier(bool(jeton), 'connexion de l\'administrateur')

        def ancien(sql, params):
            return json.loads(q(sub(sql, params)), parse_float=Decimal)

        def servi(chemin):
            st, brut = requete(h.port, 'GET', chemin, jeton=jeton)
            return st, brut

        for chemin, sql, params, champs in [
                ('/api/v1/rovers/stats?days=7', rust, ['7::int4', 'NULL'], None),
                ('/api/v1/rovers/stats?days=7&mountpoint=B1', rust, ['7::int4', "'B1'"], None),
                ('/api/v1/rovers/stats?days=7&hours=24', fixe_rs + FIXE_CARTE_AVANT,
                 ['7::int4', 'NULL', '86400::float8', 'NULL::float8'], ['heatmap']),
                ('/api/v1/stats/availability?days=30', DISPO_AVANT,
                 ['2592000::float8', '86400::float8', 'NULL', 'NULL'], ['pct', 'polls', 'slots', 'by_country']),
                ('/api/v1/stats/availability?hours=24&country=FR', DISPO_AVANT,
                 ['86400::float8', '900::float8', 'NULL', "'FR'"], ['pct', 'polls', 'slots', 'by_country'])]:
            st, js = servi(chemin)
            ref = ancien(sql, params)
            if st == 200 and js is not None:
                js = json.loads(json.dumps(js), parse_float=Decimal)
            ok = st == 200 and js is not None and all(js.get(k) == ref.get(k) for k in (champs or ref.keys()))
            verifier(ok, f'{chemin} : même réponse que l\'ancienne requête')
        # 5. Lecture en deux temps (part=summary, part=heatmap, propres au hub C) : le résumé est la réponse
        # entière sans la carte (null), la carte seule est celle de la réponse entière.
        for qs in ['days=7', 'days=30', 'days=7&mountpoint=B1']:
            st0, tout = servi('/api/v1/rovers/stats?' + qs)
            st1, resume = servi('/api/v1/rovers/stats?' + qs + '&part=summary')
            st2, carte_seule = servi('/api/v1/rovers/stats?' + qs + '&part=heatmap')
            ok = st0 == st1 == st2 == 200 and tout and resume and carte_seule
            ok = ok and resume.get('heatmap') is None and {k: v for k, v in resume.items() if k != 'heatmap'} == {k: v for k, v in tout.items() if k != 'heatmap'}
            ok = ok and carte_seule == {'days': tout['days'], 'mountpoint': tout['mountpoint'], 'heatmap': tout['heatmap']}
            verifier(bool(ok), f'rovers/stats?{qs} : part=summary et part=heatmap redonnent la réponse entière')
        st3, autre = servi('/api/v1/rovers/stats?days=7&part=autre')
        st0, tout = servi('/api/v1/rovers/stats?days=7')
        verifier(st3 == 200 and autre == tout, 'rovers/stats : une autre valeur de part est ignorée (réponse entière, comme le Rust)')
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
    import os
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(tempfile.mkdtemp(prefix='essai-rovers-carte-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if not ECHECS:
            shutil.rmtree(racine, ignore_errors=True)
    if ECHECS:
        print(f'{len(ECHECS)} échec(s) ; journaux dans {racine}')
        sys.exit(1)
    print('essai_rovers_carte : tout est bon')


if __name__ == '__main__':
    main()
