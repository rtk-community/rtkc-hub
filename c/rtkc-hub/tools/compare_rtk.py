#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""rtk.rs + hybrid.rs (Rust, oracle-gnss) et src/rtk.c, src/rtk_db.c, src/hybrid.c (C, mh-service-cli)
comparés au bit près.

Trois parties, graine fixe :

1. Calculs sans base : appariement des époques (rtk_pair : secondes extrêmes, fractions aux
   bornes de la tolérance, NaN, infinis) et message d'un mouvement brusque (rtk_message : trois
   coupables, noms quelconques, sauts arrondis au mm près des bornes d'arrondi, NaN, infinis).

2. Opérations de rtk.rs sur PostgreSQL (commande rtk_db), lancé par tools/base_jetable.sh (grappe
   jetable sur 127.0.0.1, MH_PUB_DB_URL) : deux bases neuves (une par programme) reçoivent le schéma
   du hub, puis, par scénario, les MÊMES lignes (ssr_config, bases voisines ou lointaines, liaisons
   gardées ou bloquées, historique de lignes de base pour l'ajustement réseau, alertes ouvertes) et
   la MÊME suite d'opérations : targets, set_status, store_solution, set_antennas, prune_links,
   motion_detected (mouvements gardés d'un scénario à l'autre, comme dans un processus),
   motion_cleared, run_network.

3. Couplage RTK + PPP (commande hybrid) : un HybridHub neuf par scénario reçoit une suite de
   solutions RTK (une ou deux voisines, décalage de 10 cm parfois), PPP (fixées ou non, en retard
   ou en avance), changements de référence ; chaque Step rendu est comparé puis écrit (store).

Comparés après chaque scénario : chaque réponse, puis les tables base_rtk_state, base_rtk_links,
base_rtk, base_network, base_network_history, base_hybrid_state, base_hybrid, alerts,
station_events et les notifications (pg_notify noté dans une table), sans les heures données par
now() du serveur (« since = updated_at » à la place). L'heure du Rust (Horodate::now) est fixée par
tools/heure_figee.c (LD_PRELOAD, variable MH_HEURE_FIGEE_MS) ; le C la reçoit en paramètre.

    tools/base_jetable.sh python3 -I tools/compare_rtk.py --oracle …/hub-gnss-oracle --c build/mh-service-san \\
      --heure build/heure_figee.so

Sortie du Rust (étape 7) : avec --gel, le côté Rust vient du gel (tools/rust_fige.py) : réponse de
chaque calcul (ProgFige) ; pour chaque scénario de la base, réponse de rtk_db ou hybrid et tables
de sa base après les opérations (heure du Rust fixée comme ci-dessus). Enregistré avec l'oracle
(RUST_FIGE_ENREGISTRER=1), rejoué sans lui ; au rejeu, la base du C reçoit le schéma de
mh-hubctl migrate (tools/rust_fige.migrer_c).
"""
import argparse
import json
import os
import random
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
import compare_ginan_sync as cs  # noqa: E402
import compare_ppp as cp  # noqa: E402
from rust_fige import Gel, ProgFige, cle_de, forme, migrer_c, sans_valeurs  # noqa: E402

SPECIAUX = cp.SPECIAUX
b = cg.bits
I64 = 2 ** 63


# ----------------------------------------------------------------------------- calculs sans base

def cas_pair(rnd):
    sec = rnd.choice([0, 1, -1, 1_800_000_000, rnd.randint(-10 ** 12, 10 ** 12), I64 - 1, -I64, I64 - 2])
    frac = rnd.choice([0.0, -0.0, 0.02, 0.020000000000000004, 0.019999999999999997, 0.98, 0.98 - 1e-16,
                       0.9800000000000001, 0.5, 0.2, 0.999, 0.001, 1.0, 1.5, -0.5,
                       rnd.random(), rnd.uniform(0, 0.03), rnd.uniform(0.97, 1)] + SPECIAUX)
    return {'sec': sec, 'frac': b(frac)}


def saut(rnd):
    k = rnd.random()
    if k < 0.05:
        return rnd.choice(SPECIAUX)
    if k < 0.3:
        # près d'une borne d'arrondi au mm
        return (rnd.randint(-500, 500) + rnd.choice([0.5, 0.49999999, 0.50000001])) / 1000.0
    if k < 0.35:
        return rnd.choice([1e300, -1e-300, 123456.789, -0.0004])
    return rnd.uniform(-0.5, 0.5)


def cas_message(rnd):
    return {'culprit': rnd.choice(['base', 'reference', 'either']), 'base': cg.texte(rnd),
            'reference': cg.texte(rnd), 'jump': [b(saut(rnd)) for _ in range(3)]}


def calculs(o, c, rnd, n):
    ecarts = 0
    compte = {}
    for i in range(n):
        if i % 2:
            ligne = 'rtk_pair ' + cg.hx(json.dumps(cas_pair(rnd)))
        else:
            ligne = 'rtk_message ' + cg.hx(json.dumps(cas_message(rnd)))
        a, bb = o.ask(ligne), c.ask(ligne)
        cmd = ligne.split(' ')[0]
        cle = cmd + ':' + a.split(' ')[0]
        compte[cle] = compte.get(cle, 0) + 1
        if a != bb:
            ecarts += 1
            if ecarts <= 20:
                print(f'ÉCART {cmd} : {bytes.fromhex(ligne.split(" ")[1]).decode()[:600]}\n  Rust {a}\n  C    {bb}')
    print(f'calculs : {n - ecarts}/{n} cas identiques ({", ".join(f"{k} {v}" for k, v in sorted(compte.items()))})')
    return ecarts


# ----------------------------------------------------------------------------- base de données

MONTAGES = ['BASE1', 'BASE2', 'B3', 'MÉ"T', 'X', 'LOIN']
STATUTS = ['connecting', 'waiting', 'float', 'fixed', 'down', 'error', 'no_reference']
TABLES = ('bases, base_rtk_state, base_rtk_links, base_rtk, base_network, base_network_history, base_hybrid_state,'
          ' base_hybrid, alerts, station_events, station_metadata, notif_log')


def autour(rnd, p, e):
    return [x + rnd.uniform(-e, e) for x in p]


def scenario(rnd):
    """Lignes de départ ; rend le SQL, les stations (nom → position déclarée ou None)."""
    sql = ['SET client_min_messages = warning;', f'TRUNCATE {TABLES} CASCADE;', 'DELETE FROM ssr_config;']
    if rnd.random() < 0.95:
        sql.append(
            'INSERT INTO ssr_config (id, output_password, eph_password, rtk_max_km, rtk_neighbours) VALUES '
            f"(1, 'x', 'y', {cs.lit(rnd.choice([60.0, 30.0, 0.5, 1e4, cp.r(rnd, 60, 60, 0.1)]))},"
            f" {rnd.choice([-1, 0, 1, 2, 2, 3, 6])});")
    centre = cp.ecef(rnd) if rnd.random() < 0.1 else [4201000.0, 177000.0, 4779000.0]
    stations = {}
    for mp in MONTAGES:
        if rnd.random() < 0.2:
            continue
        loin = mp == 'LOIN'
        p = autour(rnd, centre, 2e5 if loin else rnd.choice([100.0, 5e3, 3e4]))
        refs = p if rnd.random() < 0.85 else [None if rnd.random() < 0.5 else x for x in p]
        stations[mp] = refs if None not in refs else None
        rcv = {}
        if rnd.random() < 0.6:
            rcv['antenna'] = cg.antenne_texte(rnd)
        if rnd.random() < 0.4:
            rcv['antenna_serial'] = rnd.choice(['', '123', 'NONE'])
        if rnd.random() < 0.4:
            rcv['receiver'] = rnd.choice(['', '  ', 'SEPT POLARX5', 'é'])
        autres = [m for m in MONTAGES if m != mp]
        sql.append(
            'INSERT INTO bases (mountpoint, origin, identifier, state, rtk_enabled, rtk_reference, last_seen_at, ref_x,'
            ' ref_y, ref_z, ref_frame, ref_point, receiver, antenna_real, arp_height_m) VALUES ('
            f"{cs.lit(mp)}, {cs.lit(rnd.choice(['local', 'local', 'proxy', 'remote']))}, {cs.lit(mp.lower())},"
            f" {cs.lit(rnd.choice(['active'] * 5 + ['degraded', 'validation', 'archived', 'quarantine']))},"
            f" {cs.lit(rnd.random() < 0.8)}, {cs.lit(rnd.choice([None] * 4 + autres + ['INCONNUE']))},"
            f" {rnd.choice(['now()'] * 4 + [chr(39) + '-infinity' + chr(39), 'NULL', 'now() - interval ' + chr(39) + '10 minutes' + chr(39), 'now() - interval ' + chr(39) + '1 minute' + chr(39)])},"
            f" {', '.join(cp.lit3(refs))}, {cs.lit(cg.opt(rnd, cg.REPERES, 0.4))},"
            f" {cs.lit(rnd.choice([None, 'arp', 'apc_l1', 'marker']))},"
            f" {cs.lit(json.dumps(rcv)) if rcv or rnd.random() < 0.5 else 'NULL'}::jsonb,"
            f" {cs.lit(rnd.choice([None, None, 'TRM59800.00     NONE', ' ']))},"
            f" {cs.lit(None if rnd.random() < 0.4 else cp.r(rnd, 0.1, 2))});")
        if rnd.random() < 0.3:
            sql.append(f"INSERT INTO station_metadata (mountpoint, doc) VALUES ({cs.lit(mp)},"
                       f" {cs.lit(json.dumps({'receiver': {'model': rnd.choice(['MOSAIC-X5', '', 'é'])}}))}::jsonb);")
    noms = list(stations)
    paires = [(m, r) for m in noms for r in noms if m != r]
    for m, r in paires:
        k = rnd.random()
        if k < 0.15:
            sql.append(
                'INSERT INTO base_rtk_links (mountpoint, reference, status, n_epochs, n_fixed, updated_at) VALUES '
                f"({cs.lit(m)}, {cs.lit(r)}, 'fixed', 100, {rnd.choice([60, 59, 200])},"
                f" now() - interval '{rnd.choice(['30 seconds', '5 minutes'])}');")
        elif k < 0.25:
            sql.append(
                'INSERT INTO base_rtk_links (mountpoint, reference, status, n_epochs, n_fixed, updated_at) VALUES '
                f"({cs.lit(m)}, {cs.lit(r)}, 'float', {rnd.choice([300, 299, 1000])}, {rnd.choice([0, 0, 1])},"
                f" now() - interval '{rnd.choice(['10 minutes', '2 hours'])}');")
        # historique pour l'ajustement réseau
        if stations[m] and stations[r] and rnd.random() < 0.6:
            pm, pr = stations[m], stations[r]
            depl = [0.0, 0.0, 0.0] if rnd.random() < 0.7 else [rnd.uniform(-0.1, 0.1) for _ in range(3)]
            for _ in range(rnd.choice([1, 2, 3, 5, 9])):
                bruit = rnd.choice([0.002, 0.005, 0.02])
                x = [pm[i] + depl[i] + rnd.gauss(0, bruit) for i in range(3)]
                rx = [pr[i] + rnd.gauss(0, 0.001) for i in range(3)]
                if rnd.random() < 0.03:
                    x[rnd.randint(0, 2)] = rnd.choice(SPECIAUX)
                sql.append(
                    'INSERT INTO base_rtk (mountpoint, reference, at, fixed, sigma_u, x, y, z, ref_x, ref_y, ref_z) VALUES '
                    f"({cs.lit(m)}, {cs.lit(r if rnd.random() < 0.97 else None)},"
                    f" now() - interval '{rnd.choice([1, 5, 12, 25, 29, 45])} minutes',"
                    f" {cs.lit(rnd.random() < 0.95)}, {cs.lit(rnd.choice([0.01, 0.01, 0.02, 0.05]))},"
                    f" {', '.join(cs.lit(v) for v in x)}, {', '.join(cs.lit(v) for v in rx)});")
    for m in noms:
        if rnd.random() < 0.2:
            sql.append("INSERT INTO base_network_history (mountpoint, at, verdict, de, dn, du, prior_weight) VALUES "
                       f"({cs.lit(m)}, now() - interval '{rnd.choice([3, 20])} minutes', 'stable', 0, 0, 0, 1);")
        if rnd.random() < 0.15:
            sql.append(f"INSERT INTO base_network (mountpoint, verdict, de, dn, du, x, y, z, prior_weight, n_links,"
                       f" n_obs, component_size, identifiable) VALUES ({cs.lit(m)}, 'stable', 0, 0, 0, 1, 2, 3, 1, 1, 1,"
                       f" 1, true);")
        if rnd.random() < 0.2:
            sql.append("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES "
                       f"({cs.lit('rtk:motion:' + m)}, 'warning', 'gnss-ppp', {cs.lit(m)}, 'ancienne');")
        if rnd.random() < 0.1:
            sql.append("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES "
                       f"({cs.lit('hybrid:inconsistent:' + m)}, 'warning', 'gnss-ppp', {cs.lit(m)}, 'ancienne');")
    return '\n'.join(sql) + '\n', stations


def cible(rnd, stations):
    noms = list(stations) + ['INCONNUE']
    mp = rnd.choice(noms)
    ref = rnd.choice([None] + noms)
    p = stations.get(mp)
    return {'mountpoint': mp,
            'ref': [None if rnd.random() < 0.05 else b(x) for x in (p or cp.ecef(rnd))],
            'reference': ref,
            'baseline_km': None if rnd.random() < 0.2 else b(cp.r(rnd, 10, 10, 0.05)),
            'rank': rnd.choice([None, 0, 0, 1, 2, -1])}


def solution_pres(rnd, stations, t):
    p = stations.get(t['mountpoint'])
    s = cp.solution(rnd, autour(rnd, p, 0.05) if p and rnd.random() < 0.85 else None)
    return s


SAUTS = [[0.04, 0.0, 0.0], [0.0, -0.05, 0.01], [0.0, 0.0, 0.1]]


def operations(rnd, stations, now):
    ops = []
    noms = list(stations) + ['INCONNUE']
    for _ in range(rnd.randint(1, 10)):
        now += rnd.choice([1000, 5000, 30000, 30000, 200000, 700000])
        k = rnd.random()
        if k < 0.1:
            op = {'op': 'targets'}
        elif k < 0.22:
            op = {'op': 'status', 'target': cible(rnd, stations), 'status': rnd.choice(STATUTS),
                  'detail': rnd.choice([None, 'connexion', 'é"x'])}
        elif k < 0.45:
            t = cible(rnd, stations)
            sol = solution_pres(rnd, stations, t)
            op = {'op': 'store', 'target': t, 'sol': sol,
                  'reference_used': [b(x) for x in (stations.get(t['reference'] or '') or cp.ecef(rnd))],
                  'mean': {'sum': [b(cp.r(rnd, 4e6, 4e6)) for _ in range(3)],
                           'n': rnd.choice([0, 1, 7, 300, 2 ** 31 + 3, -1])},
                  'counters': {'n_epochs': rnd.choice([0, 1, 100, 2 ** 40]), 'n_fixed': rnd.choice([0, 1, 60]),
                               'signals': rnd.choice(['', 'G1C G2W E1C E5Q', 'é'])},
                  'log': rnd.random() < 0.5}
        elif k < 0.52:
            op = {'op': 'antennas', 'target': cible(rnd, stations),
                  'note': rnd.choice(['', 'antennes corrigées (ANTEX)', 'é"\\'])}
        elif k < 0.58:
            paires = [[m, r] for m in noms for r in noms if rnd.random() < 0.3]
            op = {'op': 'prune', 'keep': paires}
        elif k < 0.78:
            j = rnd.choice(SAUTS) if rnd.random() < 0.8 else [saut(rnd) for _ in range(3)]
            j = [x + rnd.uniform(-0.005, 0.005) for x in j]
            op = {'op': 'motion', 'base': rnd.choice(noms), 'reference': rnd.choice(noms), 'jump': [b(x) for x in j]}
        elif k < 0.84:
            op = {'op': 'cleared', 'base': rnd.choice(noms), 'reference': rnd.choice(noms)}
        else:
            op = {'op': 'network', 'warn': b(rnd.choice([0.02, 0.05, 0.005, 1.0, cp.r(rnd, 0.03, 0.03, 0.05)]))}
        op['now_ms'] = now
        ops.append(op)
    return ops, now


def branche(rnd, kind, sec, p, sigma, frame, fixed=True):
    cov = [0.0] * 9
    for i in range(3):
        cov[4 * i] = sigma * sigma * (2.25 if i == 2 else 1.0)
    if rnd.random() < 0.2:
        c = sigma * sigma * rnd.uniform(-0.5, 0.5)
        cov[1] = cov[3] = c
    if rnd.random() < 0.01:
        cov[rnd.randint(0, 8)] = rnd.choice(SPECIAUX)
    frac = rnd.choice([0.0] * 8 + [0.001, 0.999, 0.5])
    ar = None
    if rnd.random() < 0.3:
        nc = rnd.randint(0, 20)
        ar = {'fixed': rnd.random() < 0.7, 'n_fixed': rnd.randint(0, nc), 'n_candidates': nc}
    return {'kind': kind, 'sec': sec, 'frac': b(frac), 'pos': [b(x) for x in p], 'cov': [b(x) for x in cov],
            'frame': frame, 'fixed': fixed, 'ar': ar}


def evenements(rnd, stations, now):
    noms = list(stations) or ['INCONNUE']
    mps = rnd.sample(noms, min(len(noms), rnd.choice([1, 1, 2])))
    frame = cg.opt(rnd, ['ETRF2000', 'ITRF2020', 'RGF93v2b', 'é'], 0.3)
    ev = []
    t = {mp: 1_800_000_000 + rnd.randint(0, 1000) for mp in mps}
    tp = dict(t)
    decal = {mp: 0.0 for mp in mps}
    for _ in range(rnd.randint(5, 80)):
        mp = rnd.choice(mps)
        p = stations.get(mp) or [4201000.0, 177000.0, 4779000.0]
        k = rnd.random()
        if k < 0.5:
            t[mp] += rnd.choice([1, 1, 1, 2, 0, 15])
            for ref in rnd.sample(noms + ['VOISINE'], rnd.choice([1, 1, 2])):
                q = autour(rnd, p, 0.003)
                q = [q[i] + decal[mp] * p[i] / 6.4e6 for i in range(3)]
                ev.append({'op': 'rtk', 'mp': mp, 'reference': ref, 'now_ms': now,
                           'branch': branche(rnd, 'rtk', t[mp], q, rnd.choice([0.003, 0.004, 0.01, 0.05]),
                                             frame if rnd.random() < 0.97 else 'ITRF2014')})
        elif k < 0.93:
            tp[mp] = min(tp[mp] + rnd.choice([1, 1, 2, 3]), t[mp] + rnd.choice([0, 0, 2, 12]))
            now += rnd.choice([1000, 3000, 5000, 6000, 31000, 200000, 700000])
            ev.append({'op': 'ppp', 'mp': mp, 'now_ms': now, 'store': rnd.random() < 0.9,
                       'declared': None if rnd.random() < 0.3 else [b(x) for x in autour(rnd, p, 0.02)],
                       'branch': branche(rnd, 'ppp', tp[mp], autour(rnd, p, 0.004),
                                         rnd.choice([0.005, 0.005, 0.02]), frame, rnd.random() < 0.85)})
        elif k < 0.97:
            decal[mp] = rnd.choice([0.0, 0.0, 0.1, -0.3])
            ev.append({'op': 'rtk', 'mp': mp, 'reference': 'A', 'now_ms': now,
                       'branch': branche(rnd, 'rtk', t[mp], p, 0.004, frame)})
        else:
            ev.append({'op': 'reset', 'mp': mp, 'now_ms': now})
    return ev, now


def cols(*noms):
    return "concat_ws(',', " + ', '.join(f"COALESCE(({n})::text, '~')" for n in noms) + ')'


def ep(c):
    return f'extract(epoch FROM {c})'


def etat(url):
    requetes = [
        "SELECT 's', mountpoint, " + cols('reference', 'baseline_km', 'status', 'detail', 'since = updated_at',
                                          ep('at'), 'x', 'y', 'z', 'de', 'dn', 'du', 'sigma_e', 'sigma_n', 'sigma_u',
                                          'n_sat', 'fixed', 'ratio', 'n_epochs', 'n_fixed', 'mean_x', 'mean_y',
                                          'mean_z', 'mean_n', 'ar') + " FROM base_rtk_state ORDER BY mountpoint",
        "SELECT 'k', mountpoint, reference, " + cols('is_primary', 'baseline_km', 'status', 'detail', ep('at'), 'de',
                                                     'dn', 'du', 'sigma_u', 'n_sat', 'fixed', 'n_epochs', 'n_fixed',
                                                     'antennas') + " FROM base_rtk_links ORDER BY mountpoint, reference",
        "SELECT 'r', mountpoint, " + cols('reference', 'de', 'dn', 'du', 'sigma_e', 'sigma_n', 'sigma_u', 'n_sat',
                                          'fixed', 'ratio', 'x', 'y', 'z', 'ref_x', 'ref_y', 'ref_z')
        + " FROM base_rtk ORDER BY id",
        "SELECT 'w', mountpoint, " + cols('verdict', 'de', 'dn', 'du', 'x', 'y', 'z', 'prior_weight', 'n_links',
                                          'n_obs', 'component_size', 'identifiable', 'max_link_residual')
        + " FROM base_network ORDER BY mountpoint",
        "SELECT 'h', mountpoint, " + cols('verdict', 'de', 'dn', 'du', 'prior_weight')
        + " FROM base_network_history ORDER BY id",
        "SELECT 'y', mountpoint, " + cols(ep('at'), 'mode', 'detail', 'frame', 'x', 'y', 'z', 'sigma_h', 'sigma_u',
                                          'omega_rtk', 'score', 'threshold', 'rtk_reference', 'de', 'dn', 'du',
                                          'n_fused', 'n_single', 'n_inconsistent', 'n_refused', ep('last_fused_at'),
                                          ep('inconsistent_since')) + " FROM base_hybrid_state ORDER BY mountpoint",
        "SELECT 'z', mountpoint, " + cols(ep('at'), 'mode', 'detail', 'de', 'dn', 'du', 'sigma_h', 'sigma_u', 'score',
                                          'omega_rtk') + " FROM base_hybrid ORDER BY id",
        "SELECT 'a', key, level, source, COALESCE(mountpoint, '~'), message, COALESCE(data::text, '~'),"
        " (resolved_at IS NULL)::text FROM alerts ORDER BY id",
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


NOMS_TABLES = {'s': 'état principal', 'k': 'liaisons', 'r': 'historique RTK', 'w': 'réseau',
               'h': 'historique réseau', 'y': 'état couplé', 'z': 'historique couplé', 'a': 'alertes',
               'e': 'événements de station', 'n': 'notifications'}


def repere_vide(ra, rc, ops):
    """Écart voulu (f3f692e2, migration du repère des positions) : sans repère en vigueur dans
    settings, comme dans ces bases d'essai, un repère '' s'enregistre absent. Le Rust figé rend
    encore '' (« - »), le C rien (« ~ ») ; les deux se lisent comme le repère par défaut.
    Seuls les champs ref_frame et reference_ref_frame de targets sont concernés, et seulement
    dans ce sens : tout autre champ reste comparé tel quel.
    """
    a, c = ra.split(' '), rc.split(' ')
    if len(a) != len(ops) + 1 or len(c) != len(a) or a[0] != 'ok':
        return ra
    for i, op in enumerate(ops, 1):
        if op['op'] != 'targets' or a[i] == c[i]:
            continue
        x, y = (bytes.fromhex(v).decode().split(';') for v in (a[i], c[i]))
        if len(x) != len(y):
            continue
        lignes = []
        for lx, ly in zip(x, y):
            u, v = lx.split(' '), ly.split(' ')
            for k in (17, 18):
                if k < min(len(u), len(v)) and u[k] == '-' and v[k] == '~':
                    u[k] = '~'
            lignes.append(' '.join(u))
        a[i] = ';'.join(lignes).encode().hex()
    return ' '.join(a)


def base_de_donnees(o, c, rnd, n, gel=None, hubctl=None):
    """`o` None : rejeu du gel (sans le Rust) ; la base du Rust n'existe pas."""
    base_url = os.environ['MH_PUB_DB_URL']
    cs.psql(base_url, 'CREATE DATABASE rtk_rust; CREATE DATABASE rtk_c;')
    ur, uc = cs.url_db(base_url, 'rtk_rust'), cs.url_db(base_url, 'rtk_c')
    for u, nom in ((ur, 'rtk_rust'), (uc, 'rtk_c')):
        if o is None and u == ur:
            continue
        if o is not None:
            rep = o.ask('ginan_migrer ' + cg.hx(u))
            if rep != 'ok':
                sys.exit(f'migration : {rep}')
        else:
            migrer_c(u, hubctl)
        cs.psql(u, cp.NOTIF + f'ALTER DATABASE {nom} SET search_path = public, pg_catalog;')
    ecarts = total = 0
    sortes, compte = {}, {}
    now = 1_800_000_000_000
    for i in range(n):
        sql, stations = scenario(rnd)
        if o is not None:
            cs.psql(ur, sql)
        cs.psql(uc, sql)
        rf = cg.opt(rnd, cg.REPERES, 0.5)
        if i % 3 == 2:
            ev, now = evenements(rnd, stations, now)
            cmd = 'hybrid'
            arg = {'ref_frame': rf, 'events': ev}
        else:
            ev, now = operations(rnd, stations, now)
            cmd = 'rtk_db'
            arg = {'ref_frame': rf, 'ops': ev}

        def rust():
            rep = o.ask(cmd + ' ' + cg.hx(json.dumps(dict(arg, url=ur))))
            return sans_valeurs([rep, etat(ur)], {ur: 'base'})
        if gel:
            ra, er = gel.rust(cle_de('rtk_db', i, sql, cmd, arg), rust)
        else:
            ra, er = forme(rust())
        rc = c.ask(cmd + ' ' + cg.hx(json.dumps(dict(arg, url=uc))))
        total += 1
        if cmd == 'rtk_db':
            ra = repere_vide(ra, rc, ev)
        e = []
        if ra == 'skip' or ra != rc:
            e.append(f'réponses :\n  Rust {ra[:600]}\n  C    {rc[:600]}')
            if ra.startswith('ok ') and rc.startswith('ok '):
                for x, y, op in zip(ra.split(' ')[1:], rc.split(' ')[1:], ev):
                    if x != y:
                        e.append(f'  première différence ({op["op"]}) :\n    Rust {bytes.fromhex(x).decode()[:900]}'
                                 f'\n    C    {bytes.fromhex(y).decode()[:900]}')
                        break
        else:
            for op, x in zip(ev, ra.split(' ')[1:]):
                t = bytes.fromhex(x).decode() if x != '-' else ''
                mot = t.split(' ')
                cle = op['op'] + ':' + mot[0]
                if op['op'] == 'ppp' and mot[0] == 'ok':
                    cle += ':' + mot[2] + (':' + mot[-1] if mot[-1] in ('stored', 'err') else '')
                sortes[cle] = sortes.get(cle, 0) + 1
        ec = forme(sans_valeurs(etat(uc), {uc: 'base'}))
        for x in er:
            k = NOMS_TABLES.get(x[0])
            if x[0] == 'a' and (x[-1] != 'true' or x[5] == 'ancienne'):
                k = 'alertes (anciennes ou résolues)'
            compte[k] = compte.get(k, 0) + 1
        if er != ec:
            diff = [(a, bb) for a, bb in zip(er, ec) if a != bb][:3]
            e.append(f'tables ({len(er)} / {len(ec)} lignes) : {diff}')
        if e:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART scénario {i} ({cmd}) : {json.dumps(ev)[:600]}\n' + '\n'.join(e))
    print(f'base : {total - ecarts}/{total} scénarios identiques')
    print('opérations : ' + ', '.join(f'{k} {v}' for k, v in sorted(sortes.items())))
    print('tables (Rust, cumul des scénarios) : ' + ', '.join(f'{k} {v}' for k, v in sorted(compte.items())))
    return ecarts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--heure', required=True, help='tools/heure_figee.c compilé (LD_PRELOAD de l\'oracle)')
    ap.add_argument('--cas', type=int, default=4000)
    ap.add_argument('--scenarios', type=int, default=300)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    ap.add_argument('--hubctl', help='mh-hubctl (schéma de la base du C au rejeu ; défaut build/mh-hubctl-san)')
    args = ap.parse_args()
    gel = Gel(args.gel) if args.gel else None
    rnd = random.Random(args.graine)
    o = cg.Prog(['env', 'LD_PRELOAD=' + str(Path(args.heure).resolve()), args.oracle]) \
        if gel is None or gel.enregistrer else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
        if args.valgrind else []
    c = cg.Prog(vg + [str(Path(args.c).resolve()), 'oracle'])
    # Avec --gel, les calculs du Rust viennent du gel (ProgFige ; sans --gel, tout droit à l'oracle).
    ecarts = calculs(ProgFige(gel, o, '/nonexistent') if gel else o, c, rnd, args.cas)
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


if __name__ == '__main__':
    main()
