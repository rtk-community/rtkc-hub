#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""ppp.rs (Rust, oracle-gnss) et src/ppp.c + src/ppp_db.c (C, mh-service-cli) comparés au bit près.

Deux parties, graine fixe :

1. Calculs sans base (commandes ppp_calc, ppp_edge, ppp_mean) : convention de point
   (ref_point_of, libellés), antenne nulle, décalage ARP → point (ANTEX tiré parmi quelques
   fichiers, hauteur d'ARP), décalage ENU, changement de repère, repère suspect, solution ramenée
   dans le repère de la base, fixation solide, statut, écart ENU ; fil de l'eau (LiveEdge) sur des
   suites d'époques avec retards, rattrapages et sauts ; moyenne glissante. Réels tirés près des
   valeurs réelles, avec des NaN, des infinis et des zéros signés.

2. Opérations sur PostgreSQL (commande ppp_db), lancé par tools/base_jetable.sh (grappe jetable
   sur 127.0.0.1, MH_PUB_DB_URL) : deux bases neuves (une par programme) reçoivent le schéma du
   hub (db::migrate du Rust), puis, par scénario, les MÊMES lignes (ssr_config, bases suivies ou
   non, état PPP et alerte d'écart précédents) et la MÊME suite d'opérations : settings, targets,
   set_status, store_solution, check_offset, adopt_reference, store_atmo. Comparés : chaque
   réponse ; puis les tables base_ppp_state (sans updated_at ni since, remplacés par « since =
   updated_at »), base_ppp (sans id ni at), alerts (sans les heures : close ou non), bases
   (référence et sa source), base_positions (sans id ni at), base_atmo (sans at), station_events
   (sans les heures) et les notifications envoyées (pg_notify remplacé, dans le chemin de
   recherche, par une fonction qui les note dans une table).

    tools/base_jetable.sh python3 -I tools/compare_ppp.py --oracle …/hub-gnss-oracle --c build/mh-service-san

Sortie du Rust (étape 7) : avec --gel, le côté Rust vient du gel (tools/rust_fige.py) : réponse de
chaque calcul (ProgFige) ; pour chaque scénario de la base, réponse de ppp_db et tables de sa base
après les opérations. Enregistré avec l'oracle (RUST_FIGE_ENREGISTRER=1), rejoué sans lui ; au
rejeu, la base du C reçoit le schéma de mh-hubctl migrate (tools/rust_fige.migrer_c).
"""
import argparse
import json
import math
import os
import random
import shutil
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
from rust_fige import Gel, ProgFige, cle_de, forme, migrer_c, sans_valeurs  # noqa: E402
import compare_ginan_sync as cs  # noqa: E402

SYS = ['gps', 'glonass', 'galileo', 'sbas', 'qzss', 'beidou', 'navic']
SPECIAUX = [float('nan'), float('inf'), float('-inf'), -0.0, 0.0]


def r(rnd, centre, ecart, p_special=0.02):
    if rnd.random() < p_special:
        return rnd.choice(SPECIAUX)
    return centre + rnd.uniform(-ecart, ecart)


def b(x):
    return cg.bits(x)


def ecef(rnd):
    k = rnd.random()
    if k < 0.03:
        return [rnd.choice(SPECIAUX) for _ in range(3)]
    if k < 0.06:
        return [r(rnd, 0, 1e7) for _ in range(3)]
    lat, lon = math.radians(rnd.uniform(-89, 89)), math.radians(rnd.uniform(-180, 180))
    h = rnd.uniform(-100, 3000)
    a, e2 = 6378137.0, 6.69437999014e-3
    n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
    return [(n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - e2) + h) * math.sin(lat)]


def pres(rnd, p):
    """Un point voisin de p (référence, déclaration) : quelques mm à quelques m, ou loin."""
    k = rnd.random()
    if k < 0.1:
        return ecef(rnd)
    e = rnd.choice([0.002, 0.02, 0.06, 0.5, 3.0])
    return [x + rnd.uniform(-e, e) for x in p]


def sat(rnd):
    return {'sys': rnd.choice(SYS), 'prn': rnd.randint(1, 64)}


def num(rnd, centre, ecart):
    # Nombres JSON courts : serde_json (sans « float_roundtrip ») arrondit faux d'un ulp certains
    # textes à 17 chiffres, jansson jamais ; l'écart viendrait de la lecture de l'essai, pas du port.
    return round(centre + rnd.uniform(-ecart, ecart), 9)


def refus(rnd):
    k = rnd.choice(['no_phase_bias', 'too_few_candidates', 'numerical', 'search_incomplete', 'single_candidate',
                    'success_rate', 'ratio', 'inconsistent', 'residual', 'position_not_fixed',
                    'position_imprecise', 'hold_released'])
    d = {'kind': k}
    n = rnd.randint(0, 40)
    if k == 'too_few_candidates':
        d.update(n=n, min=rnd.randint(0, 8))
    elif k == 'success_rate':
        d.update(p=num(rnd, 0.9, 0.1), min=0.999, n=n)
    elif k == 'ratio':
        d.update(ratio=num(rnd, 2, 2), threshold=3.0)
    elif k == 'inconsistent':
        d.update(distance=num(rnd, 1, 1), threshold=0.5, n=n)
        if rnd.random() < 0.6:
            d['sat'] = sat(rnd) if rnd.random() < 0.8 else None
    elif k == 'residual':
        d.update(sat=sat(rnd), band=rnd.randint(0, 3), sigma=num(rnd, 5, 3))
    elif k == 'position_not_fixed':
        d.update(ratio=num(rnd, 5, 4), max=2.0, n_fixed=rnd.randint(0, 9), n=n)
    elif k == 'position_imprecise':
        d.update(sigma_h_m=num(rnd, 0.02, 0.02), sigma_u_m=num(rnd, 0.04, 0.04), max_h_m=0.02, max_u_m=0.04,
                 n_fixed=rnd.randint(0, 9), n=n)
    elif k == 'hold_released':
        d.update(sat=sat(rnd), band=rnd.randint(0, 3), detail=rnd.choice(['saut', 'résidu 6,3 σ', '', 'a"b\\c']))
    return d


def ar(rnd):
    if rnd.random() < 0.4:
        return None
    a = {'fixed': rnd.random() < 0.5, 'ratio': num(rnd, 4, 4), 'success_rate': num(rnd, 0.9, 0.1),
         'n_candidates': rnd.randint(0, 30), 'n_fixed': rnd.randint(0, 30), 'n_held': rnd.randint(0, 30),
         'max_resid_sigma': num(rnd, 2, 2), 'consistency': num(rnd, 0.5, 0.5),
         'pos_var_ratio': rnd.choice([0.0, 1.0, num(rnd, 3, 3)]),
         'excluded': [[sat(rnd), rnd.choice(['résidu 6,3 σ', 'χ² 43 > 24', '', '"x"'])]
                      for _ in range(rnd.choice([0, 0, 1, 3]))],
         'refusal': None, 'reason': None}
    if rnd.random() < 0.6:
        a['refusal'] = refus(rnd)
        a['reason'] = rnd.choice(['ratio 1,2 < 3', 'trop peu de candidats', 'x'])
    return a


def solution(rnd, pos=None):
    p = pos if pos is not None else ecef(rnd)
    k = rnd.random()
    if k < 0.03:
        t = rnd.choice([float('nan'), 8.5e12, -1e12, 1e12, 0.0, -1.5])
    else:
        t = 1.7e9 + rnd.uniform(0, 1e8)
    fixed = rnd.random() < 0.5
    sig = rnd.choice([0.005, 0.01, 0.03, 0.2, 2.0])
    big = rnd.random() < 0.05
    return {
        't': b(t), 'pos': [b(x) for x in p],
        'sigma': [b(r(rnd, sig, sig)) for _ in range(3)],
        'ztd_wet': b(r(rnd, 0.15, 0.1)), 'rms_code': b(r(rnd, 1, 1)), 'rms_phase': b(r(rnd, 0.01, 0.01)),
        'ratio': b(r(rnd, 3, 3)),
        'n_sat': rnd.choice([0, 3, 4, 9, 17]) if not big else 2 ** 32 + rnd.randint(0, 9),
        'n_obs': rnd.randint(0, 80) if not big else 2 ** 31 + rnd.randint(0, 9),
        'n_rejected': rnd.randint(0, 5),
        'epochs': rnd.choice([0, 1, 10, 600, 100000]) if not big else 2 ** 63 - 1,
        'fixed': fixed, 'ar': ar(rnd),
    }


def opt3(rnd, p_null=0.2, autour=None):
    if rnd.random() < p_null:
        return None
    return [b(x) for x in (pres(rnd, autour) if autour else ecef(rnd))]


# ----------------------------------------------------------------------------- calculs sans base

def cas_calc(rnd, atx):
    pos = ecef(rnd)
    sol = solution(rnd, pres(rnd, pos))
    return {
        'env': cg.opt(rnd, cg.REPERES, 0.5),
        'ref_point': cg.opt(rnd, cg.POINTS, 0.3),
        'announced': None if rnd.random() < 0.3 else cg.antenne_texte(rnd),
        'atx': None if rnd.random() < 0.2 else rnd.choice(atx),
        'antenna': rnd.choice(['TRM59800.00     NONE', 'TRM59800.00     SCIS', 'LEIAR20         LEIM',
                               'HXCGNSS_A       NONE', 'INCONNUE', '', 'TRM59800.00']),
        'serial': rnd.choice(['', '', 'NONE', '12345', 'X']),
        'height': None if rnd.random() < 0.3 else b(r(rnd, 0.1, 2)),
        'pos': [b(x) for x in pos],
        'd': [b(r(rnd, 0, 0.2)) for _ in range(3)],
        'ref': [b(x) for x in pres(rnd, pos)],
        'declared': [b(x) for x in pres(rnd, pos)],
        'from': cg.opt(rnd, cg.REPERES, 0.3),
        'to': cg.opt(rnd, cg.REPERES, 0.3),
        'sol': sol,
    }


def cas_edge(rnd):
    t = 1.7e9 + rnd.uniform(0, 1e6)
    lat = rnd.uniform(0.5, 3)
    out = []
    for _ in range(rnd.randint(1, 60)):
        k = rnd.random()
        if k < 0.6:
            t += rnd.choice([1, 1, 1, 5, 0.5])
        elif k < 0.8:
            lat += rnd.uniform(-2, 20)
            t += 1
        elif k < 0.9:
            lat = rnd.uniform(0, 3)
        elif k < 0.95:
            t += rnd.choice([40, 120, -3])
        else:
            out.append([b(rnd.choice(SPECIAUX + [t])), b(rnd.choice(SPECIAUX + [t + lat]))])
            continue
        out.append([b(t), b(t + lat)])
    return out


def cas_mean(rnd):
    p = ecef(rnd)
    return [[b(x + rnd.uniform(-0.01, 0.01)) if rnd.random() > 0.01 else b(rnd.choice(SPECIAUX)) for x in p]
            for _ in range(rnd.choice([0, 1, 2, 5, 30]))]


def calculs(o, c, rnd, n, atx):
    ecarts = 0
    compte = {}
    for i in range(n):
        k = i % 4
        if k < 2:
            ligne = 'ppp_calc ' + cg.hx(json.dumps(cas_calc(rnd, atx)))
        elif k == 2:
            ligne = 'ppp_edge ' + cg.hx(json.dumps(cas_edge(rnd)))
        else:
            ligne = 'ppp_mean ' + cg.hx(json.dumps(cas_mean(rnd)))
        a, bb = o.ask(ligne), c.ask(ligne)
        cmd = ligne.split(' ')[0]
        compte[cmd] = compte.get(cmd, 0) + 1
        if a == 'skip':
            compte['skip'] = compte.get('skip', 0) + 1
        if a != bb:
            ecarts += 1
            if ecarts <= 20:
                print(f'ÉCART {cmd} : {bytes.fromhex(ligne.split(" ")[1]).decode()[:600]}\n  Rust {a}\n  C    {bb}')
    print(f'calculs : {n - ecarts}/{n} cas identiques ({", ".join(f"{k} {v}" for k, v in sorted(compte.items()))})')
    return ecarts


# ----------------------------------------------------------------------------- base de données

MONTAGES = ['BASE1', 'BASE2', 'B3', 'MÉ"T', 'X']
STATUTS = ['connecting', 'waiting', 'converging', 'float', 'fixed', 'down', 'error']

NOTIF = """
CREATE TABLE IF NOT EXISTS notif_log (id BIGSERIAL PRIMARY KEY, canal TEXT, charge TEXT);
CREATE OR REPLACE FUNCTION public.pg_notify(c TEXT, p TEXT) RETURNS void LANGUAGE sql
  AS $$ INSERT INTO notif_log (canal, charge) VALUES (c, p) $$;
"""


def lit3(p):
    return [cs.lit(x) for x in p]


def scenario(rnd):
    sql = ['SET client_min_messages = warning;',
           'TRUNCATE bases, base_ppp_state, base_ppp, base_positions, base_atmo, alerts, station_events,'
           ' notif_log CASCADE;', 'DELETE FROM ssr_config;']
    if rnd.random() < 0.95:
        v = lambda c, e: r(rnd, c, e, 0.05)  # noqa: E731
        sql.append(
            'INSERT INTO ssr_config (id, output_password, eph_password, enabled, output_mountpoint, ppp_mountpoint,'
            ' ppp_interval_s, ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint,'
            ' rtk_max_km, rtk_neighbours) VALUES (1, \'x\', \'y\', '
            f"{cs.lit(rnd.random() < 0.5)}, {cs.lit(rnd.choice(['SSRA00RTK0', 'OUT', 'é']))},"
            f" {cs.lit(rnd.choice([None, '', '  ', ' PPP1 ', 'SSR\t', 'é']))}, {cs.lit(v(5, 6))}, {cs.lit(v(60, 70))},"
            f" {cs.lit(v(0.05, 0.06))}, {cs.lit(rnd.random() < 0.5)}, {cs.lit(rnd.random() < 0.5)},"
            f" {cs.lit(rnd.random() < 0.5)}, {cs.lit(v(60, 60))}, {rnd.randint(-2, 6)});")
    mps = []
    for mp in MONTAGES:
        if rnd.random() < 0.3:
            continue
        mps.append(mp)
        p = ecef(rnd)
        refs = p if rnd.random() < 0.7 else [None if rnd.random() < 0.5 else x for x in p]
        rcv = {}
        if rnd.random() < 0.6:
            rcv['antenna'] = cg.antenne_texte(rnd)
        if rnd.random() < 0.4:
            rcv['antenna_serial'] = rnd.choice(['', '123', 'NONE'])
        sql.append(
            'INSERT INTO bases (mountpoint, origin, identifier, state, ppp_enabled, ref_x, ref_y, ref_z, ref_source,'
            ' ref_frame, ref_point, receiver, antenna_real, arp_height_m) VALUES ('
            f"{cs.lit(mp)}, {cs.lit(rnd.choice(['local', 'local', 'proxy', 'remote']))}, {cs.lit(mp.lower())},"
            f" {cs.lit(rnd.choice(['active'] * 4 + ['validation', 'archived']))}, {cs.lit(rnd.random() < 0.8)},"
            f" {', '.join(lit3(refs))}, {cs.lit(rnd.choice([None, 'declared', 'rtcm1005', 'ppp']))},"
            f" {cs.lit(cg.opt(rnd, cg.REPERES, 0.3))}, {cs.lit(rnd.choice([None, 'arp', 'apc_l1', 'marker']))},"
            f" {cs.lit(json.dumps(rcv)) if rcv or rnd.random() < 0.5 else 'NULL'}::jsonb,"
            f" {cs.lit(rnd.choice([None, 'TRM59800.00     NONE', 'LEIAR20         LEIM']))},"
            f" {cs.lit(None if rnd.random() < 0.4 else r(rnd, 0.1, 2))});")
        if rnd.random() < 0.5:
            st = rnd.choice(STATUTS)
            m = [r(rnd, x, 0.01, 0.03) if isinstance(x, float) else 1.0 for x in p]
            n = rnd.choice([None, 0, 5, 100, 1000])
            if rnd.random() < 0.2:
                m[rnd.randint(0, 2)] = None
            sql.append(
                'INSERT INTO base_ppp_state (mountpoint, status, detail, updated_at, since, mean_x, mean_y, mean_z,'
                f" mean_n) VALUES ({cs.lit(mp)}, {cs.lit(st)}, 'avant', now() - interval '1 hour',"
                f" now() - interval '2 hours', {', '.join(lit3(m))}, {cs.lit(n)});")
        if rnd.random() < 0.3:
            sql.append("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES "
                       f"({cs.lit('ppp:offset:' + mp)}, 'warning', 'ppp', {cs.lit(mp)}, 'ancienne');")
    return '\n'.join(sql) + '\n', mps


def feed(rnd):
    return {'frames': rnd.randint(0, 10 ** 6), 'ephemerides': rnd.randint(0, 999), 'msm': rnd.randint(0, 10 ** 5),
            'epochs': rnd.randint(0, 10 ** 5), 'processed': rnd.randint(0, 10 ** 5), 'errors': rnd.randint(0, 9),
            'last_error': rnd.choice([None, 'flux coupé', 'a"b\\c\n']), 'ssr_sats': rnd.randint(0, 60),
            'ssr_messages': rnd.randint(0, 10 ** 6), 'provider': rnd.choice(['', 'SSRA00RTK0', 'é']),
            'antenna_model': rnd.choice([None, 'TRM59800.00     NONE']), 'point': rnd.choice([None, 'ARP', 'APC L1']),
            'late': rnd.randint(0, 99), 'lag_s': b(r(rnd, 1, 1, 0.1))}


def atmo(rnd, mps):
    return {'station': rnd.choice(mps + ['INCONNUE']) if mps else 'INCONNUE',
            'lat': b(r(rnd, 0.8, 0.5)), 'lon': b(r(rnd, 0.1, 0.5)), 'h': b(r(rnd, 100, 300)),
            't': b(1.7e9 + rnd.uniform(0, 1e8)), 'zhd': b(r(rnd, 2.3, 0.1)), 'zwd': b(r(rnd, 0.15, 0.1)),
            'zwd_sigma': b(r(rnd, 0.01, 0.01)),
            'slants': [{'sat': sat(rnd), 'az': num(rnd, 3, 3), 'el': num(rnd, 0.7, 0.7), 'lat_pp': num(rnd, 0.8, 0.1),
                        'lon_pp': num(rnd, 0.1, 0.1), 'mf': num(rnd, 1.5, 0.5), 'stec_tecu': num(rnd, 20, 20),
                        'sigma_tecu': num(rnd, 0.5, 0.5)} for _ in range(rnd.choice([0, 1, 4]))]}


def operations(rnd, mps):
    ops = []
    for _ in range(rnd.randint(1, 8)):
        mp = rnd.choice(mps + ['INCONNUE']) if mps and rnd.random() < 0.9 else 'INCONNUE'
        k = rnd.random()
        if k < 0.08:
            ops.append({'op': 'settings'})
        elif k < 0.16:
            ops.append({'op': 'targets'})
        elif k < 0.3:
            ops.append({'op': 'status', 'mp': mp, 'status': rnd.choice(STATUTS),
                        'detail': rnd.choice([None, 'connexion', 'é"x'])})
        elif k < 0.6:
            sol = solution(rnd)
            ops.append({'op': 'store', 'mp': mp, 'sol': sol,
                        'reference': opt3(rnd, 0.3, [cg_f(x) for x in sol['pos']]),
                        'mean': {'sum': [b(r(rnd, 4e6, 4e6)) for _ in range(3)],
                                 'n': rnd.choice([0, 1, 7, 300, 2 ** 31 + 3, -1])},
                        'age': None if rnd.random() < 0.3 else b(r(rnd, 5, 5, 0.1)), 'feed': feed(rnd),
                        'ssr': rnd.choice(['SSRA00RTK0', '', 'é']), 'log': rnd.random() < 0.5})
        elif k < 0.75:
            sol = solution(rnd)
            ops.append({'op': 'offset', 'mp': mp, 'sol': sol,
                        'reference': opt3(rnd, 0.15, [cg_f(x) for x in sol['pos']]),
                        'warn': b(r(rnd, 0.05, 0.05, 0.05)), 'hint': rnd.choice([None, None, 'ETRF2000', 'é"'])})
        elif k < 0.88:
            ops.append({'op': 'adopt', 'mp': mp, 'min_n': rnd.choice([0, 1, 5, 100, 1001, -5])})
        else:
            ops.append({'op': 'atmo', 'atmo': atmo(rnd, mps)})
    return ops


def cg_f(h):
    return cs.f64(h)


def etat(url):
    requetes = [
        "SELECT 'p', mountpoint, status, COALESCE(detail, '~'), (since = updated_at)::text, COALESCE(at::text, '~'),"
        " concat_ws(',', x, y, z, lat, lon, h, sigma_e, sigma_n, sigma_u, de, dn, du, n_sat, n_obs, n_rejected, fixed,"
        " ratio, rms_code, rms_phase, ztd_wet, epochs, mean_x, mean_y, mean_z, mean_n), COALESCE(ssr_mountpoint, '~'),"
        " COALESCE(ssr_age_s::text, '~'), COALESCE(feed::text, '~'), COALESCE(ar::text, '~')"
        " FROM base_ppp_state ORDER BY mountpoint",
        "SELECT 'l', mountpoint, concat_ws(',', de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, ztd_wet,"
        " x, y, z) FROM base_ppp ORDER BY id",
        "SELECT 'a', key, level, source, COALESCE(mountpoint, '~'), message, COALESCE(data::text, '~'),"
        " (resolved_at IS NULL)::text FROM alerts ORDER BY id",
        "SELECT 'b', mountpoint, concat_ws(',', ref_x, ref_y, ref_z), COALESCE(ref_source, '~') FROM bases"
        " ORDER BY mountpoint",
        "SELECT 'q', mountpoint, source, concat_ws(',', x, y, z, lat, lon, h) FROM base_positions ORDER BY id",
        "SELECT 'm', mountpoint, concat_ws(',', t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma), slants::text"
        " FROM base_atmo ORDER BY mountpoint",
        "SELECT 'e', mountpoint, seq::text, type, severity, message, COALESCE(data::text, '~') FROM station_events"
        " ORDER BY mountpoint, seq",
        "SELECT 'n', canal, charge FROM notif_log ORDER BY id",
    ]
    out = []
    for q in requetes:
        lignes = cs.psql(url, q + ';', rows=True)
        if lignes and lignes[-1] and lignes[-1][-1].endswith('\n'):
            lignes[-1][-1] = lignes[-1][-1][:-1]
        out += [x for x in lignes if x != ['']]
    return out


def base_de_donnees(o, c, rnd, n, gel=None, hubctl=None):
    """`o` None : rejeu du gel (sans le Rust) ; la base du Rust n'existe pas."""
    base_url = os.environ['MH_PUB_DB_URL']
    cs.psql(base_url, 'CREATE DATABASE ppp_rust; CREATE DATABASE ppp_c;')
    ur, uc = cs.url_db(base_url, 'ppp_rust'), cs.url_db(base_url, 'ppp_c')
    for u, nom in ((ur, 'ppp_rust'), (uc, 'ppp_c')):
        if o is None and u == ur:
            continue
        if o is not None:
            rep = o.ask('ginan_migrer ' + cg.hx(u))
            if rep != 'ok':
                sys.exit(f'migration : {rep}')
        else:
            migrer_c(u, hubctl)
        cs.psql(u, NOTIF + f'ALTER DATABASE {nom} SET search_path = public, pg_catalog;')
    ecarts = total = 0
    sortes, compte = {}, {}
    for i in range(n):
        sql, mps = scenario(rnd)
        if o is not None:
            cs.psql(ur, sql)
        cs.psql(uc, sql)
        ops = operations(rnd, mps)
        rf = cg.opt(rnd, cg.REPERES, 0.5)

        def rust():
            rep = o.ask('ppp_db ' + cg.hx(json.dumps({'url': ur, 'ref_frame': rf, 'ops': ops})))
            return sans_valeurs([rep, etat(ur)], {ur: 'base'})
        if gel:
            ra, er = gel.rust(cle_de('ppp_db', i, sql, rf, ops), rust)
        else:
            ra, er = forme(rust())
        rc = c.ask('ppp_db ' + cg.hx(json.dumps({'url': uc, 'ref_frame': rf, 'ops': ops})))
        total += 1
        e = []
        if ra == 'skip' or ra != rc:
            e.append(f'réponses :\n  Rust {ra[:400]}\n  C    {rc[:400]}')
        else:
            for op, x in zip(ops, ra.split(' ')[1:]):
                t = bytes.fromhex(x).decode() if x != '-' else ''
                cle = op['op'] + ':' + t.split(' ')[0]
                sortes[cle] = sortes.get(cle, 0) + 1
        ec = forme(sans_valeurs(etat(uc), {uc: 'base'}))
        for x in er:
            k = {'a': 'alertes d\'écart ouvertes' if x[-1] == 'true' and x[5] != 'ancienne' else None,
                 'l': 'lignes d\'historique', 'q': 'positions adoptées', 'e': 'événements de station',
                 'n': 'notifications', 'p': 'état sans heure de solution' if x[0] == 'p' and x[5] == '~' else None
                 }.get(x[0])
            if k:
                compte[k] = compte.get(k, 0) + 1
        if er != ec:
            diff = [(a, bb) for a, bb in zip(er, ec) if a != bb][:3]
            e.append(f'tables ({len(er)} / {len(ec)} lignes) : {diff}')
        if e:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART scénario {i} : ops {json.dumps(ops)[:800]}\n' + '\n'.join(e))
    print(f'base : {total - ecarts}/{total} scénarios identiques')
    print('opérations : ' + ', '.join(f'{k} {v}' for k, v in sorted(sortes.items())))
    print('tables (Rust, cumul des scénarios) : ' + ', '.join(f'{k} {v}' for k, v in sorted(compte.items())))
    return ecarts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--cas', type=int, default=20000)
    ap.add_argument('--scenarios', type=int, default=300)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    ap.add_argument('--hubctl', help='mh-hubctl (schéma de la base du C au rejeu ; défaut build/mh-hubctl-san)')
    args = ap.parse_args()
    gel = Gel(args.gel) if args.gel else None
    rnd = random.Random(args.graine)
    racine = Path(tempfile.mkdtemp(prefix='ppp-'))
    try:
        o = cg.Prog([args.oracle]) if gel is None or gel.enregistrer else None
        vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
            if args.valgrind else []
        c = cg.Prog(vg + [str(Path(args.c).resolve()), 'oracle'])
        atx = cg.fichiers_antex(racine, rnd)
        # Avec --gel, les calculs du Rust viennent du gel (ProgFige ; sans --gel, tout droit à l'oracle).
        ecarts = calculs(ProgFige(gel, o, racine) if gel else o, c, rnd, args.cas, atx)
        if args.scenarios:
            ecarts += base_de_donnees(o, c, rnd, args.scenarios, gel, args.hubctl)
        if o:
            o.close()
        if c.close() != 0:
            ecarts += 1
            print('ÉCART : le programme C ne s\'est pas arrêté proprement (valgrind ou ASan)')
        defauts = gel.fin() if gel else []
        for x in defauts:
            print('DÉFAUT ' + x)
        print(f'TOTAL : {args.cas} cas et {args.scenarios} scénarios, {ecarts} écarts')
        sys.exit(1 if ecarts or defauts else 0)
    finally:
        shutil.rmtree(racine, ignore_errors=True)


if __name__ == '__main__':
    main()
