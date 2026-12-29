#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""ssr.rs et le service gnss-ssr (Rust, oracle-gnss) contre src/ssr.c, src/ssr_db.c,
src/ssr_service.c (C, mh-service-cli), au bit près.

Trois parties, graine fixe :

1. Calculs sans base (ssr_calc) : identifiant effectif, compte réservé (SSR_RESERVED_ACCOUNTS),
   groupe de bascule, identifiants présents, point de connexion (caster local ou externe, TLS et
   autorité ajoutée SSR_TLS_CA_FILE, identifiants saisis ou tirés d'une variable SSR_AUTH_…),
   écho de Ginan, réglages de combinaison, écarts tolérés ; noms et valeurs tirés au hasard
   (blancs Unicode, variables hors préfixe, valeurs sans « : »…).

2. Accès à la base (ssr_db), sur une base PostgreSQL jetable (tools/base_jetable.sh, 127.0.0.1) :
   deux bases neuves (une par programme) reçoivent le schéma du hub, puis par scénario les MÊMES
   lignes et la MÊME suite d'opérations (config, sources, set_source_status, store_source_stats,
   store_source_comparison et son relevé quotidien, set_state, fresh_station_atmo, set_active).

3. Le service (ssr_debut, ssr_phase, ssr_fin) : un faux caster par programme, sur 127.0.0.1,
   sert les sources (flux simulés par l'oracle, commande ssr_flux : éphémérides, corrections d'un
   à quatre fournisseurs, bruitées, parfois aberrantes, IGS SSR ou RTCM SSR, repère annoncé) et
   reçoit la publication du flux combiné. Chaque phase : l'heure avance de 10 s (heure figée,
   tools/heure_figee.c pour le Rust), un tour de la boucle de main (rechargement, statistiques,
   combinaison et publication), puis le faux caster livre les données de la phase et les lecteurs
   les lisent. Aléas : bascule (groupes, priorités, source muette), refus 401, compte réservé,
   source modifiée en cours de route, publication refusée, atmosphère des bases, désactivation.

Comparés après chaque phase : l'état en mémoire (état et statistiques de chaque lecteur,
compteurs de publication, IOD SSR, sources combinées), les tables ssr_source_state, ssr_state,
ssr_source_daily, alerts et les notifications (sans les heures données par now() du serveur),
les requêtes reçues par le faux caster et les octets publiés.

    tools/base_jetable.sh python3 -I tools/compare_ssr.py --oracle …/hub-gnss-oracle --c build/mh-service-san \\
      --heure build/heure_figee.so

Sortie du Rust (étape 7) : avec --gel, le côté Rust vient du gel (tools/rust_fige.py) : chaque
réponse de l'oracle (calculs, ssr_db, ssr_debut, ssr_phase, ssr_fin, et les flux simulés de
ssr_flux, gardés en entier), et après chaque scénario de la base ou chaque phase du service, les
tables de sa base, les requêtes reçues par son faux caster et les octets qu'il a publiés. Adresse de
la base jetable et port du faux caster, propres au passage, remplacés par « <base> », « <port> ».
Enregistré avec l'oracle (RUST_FIGE_ENREGISTRER=1), rejoué sans lui : ni oracle, ni base, ni faux
caster du côté Rust ; la base du C reçoit le schéma de mh-hubctl migrate (rust_fige.migrer_c).
Le relevé date d'avant le changement de nom du logiciel : au rejeu, les scénarios reprennent le point
de montage d'office de ce moment et le nom du client NTRIP de ssr_calc est ramené au sien
(compare_gnss_sim.py). Un écart voulu : sans_bascule_solitaire.
"""
import argparse
import base64
import json
import os
import random
import socket
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
import compare_ginan_sync as cs  # noqa: E402
import compare_ppp as cp  # noqa: E402
from compare_gnss_sim import SORTIE_DU_RELEVE, calcul_du_releve  # noqa: E402
from rust_fige import Gel, cle_de, forme, migrer_c, sans_valeurs, taille  # noqa: E402

b = cg.bits
SPECIAUX = cp.SPECIAUX
ENV_FIXE = {'JWT_SECRET': 'x' * 40, 'MAPI_PASSWORD': 'essai', 'RUST_LOG': 'off', 'MH_LOG': 'error'}


# ----------------------------------------------------------------------------- côté Rust figé

class RustFige:
    """L'oracle Rust (une commande, une réponse) vu à travers le gel : la commande (sans les valeurs
    propres au passage) et son rang forment la clé ; la réponse est relevée à l'enregistrement et
    relue au rejeu (prog None). `valeurs` {valeur du passage : nom} : mises à jour par le pilote ;
    dans la réponse rendue, « <nom> » reprend la valeur de ce passage (dossier des calculs)."""

    def __init__(self, gel, prog):
        self.gel, self.prog, self.n, self.valeurs = gel, prog, 0, {}

    def ask(self, ligne):
        self.n += 1
        cmd, _, hx = ligne.partition(' ')
        corps = bytes.fromhex(hx).decode('utf-8', 'surrogateescape') if hx not in ('', '-') else hx
        r = self.gel.rust(cle_de('ask', self.n, cmd, sans_valeurs(corps, self.valeurs)),
                          lambda: sans_valeurs(self.prog.ask(ligne), self.valeurs))
        for x, nom in self.valeurs.items():
            r = r.replace(f'<{nom}>', x)
        return r

    def close(self):
        return self.prog.close() if self.prog else 0


# Base du côté Rust au rejeu du gel : elle n'existe pas ; son adresse est remplacée par « <base> »
# dans les commandes, comme celle de la base jetable à l'enregistrement.
BASE_ABSENTE = 'postgres://127.0.0.1/base-du-rust-absente'


class CasterAbsent:
    """Faux caster du côté Rust au rejeu du gel : il n'existe pas (ses relevés viennent du gel)."""
    port = 0

    def __init__(self):
        self.ouverts, self.refuses = set(), set()

    def bilan(self):
        return None

    def livrer(self, mp, morceaux):
        pass

    def oublier(self, mp):
        pass

    def fermer(self):
        pass


def releve_rust(gel, cle, calcul, valeurs):
    """Relevé du côté Rust (tables, faux caster) : à travers le gel s'il y en a un, sous la forme
    comparée (rust_fige.forme), valeurs du passage remplacées."""
    if gel:
        return gel.rust(cle, lambda: sans_valeurs(calcul(), valeurs))
    return forme(sans_valeurs(calcul(), valeurs))


# ----------------------------------------------------------------------------- tirages

def nom(rnd):
    return cg.blancs(rnd, rnd.choice(['IGS', 'CNES', 'ginan', 'Ginan', 'eph', 'é', 'src-1', 'ESA ssr', '',
                                      cg.texte(rnd, 8)]))


def opt(rnd, valeurs, p=0.3):
    return None if rnd.random() < p else rnd.choice(valeurs)


def reel(rnd, centre, ecart, p=0.05):
    if rnd.random() < p:
        return rnd.choice(SPECIAUX + [1e300, -1e300, 5e-324])
    return centre + rnd.uniform(-ecart, ecart)


AUTH = ['SSR_AUTH_IGS', 'SSR_AUTH_A1', 'SSR_AUTH_', 'DATABASE_URL', 'SSR_AUTH_É', 'SSR_AUTH_X-Y', ' SSR_AUTH_IGS ',
        'SSR_AUTH_CNES', '', '  ']


def source(rnd, i=None):
    return {
        'id': i if i is not None else rnd.choice([1, 2, 3, 77, 2 ** 40, -5, 0]),
        'name': nom(rnd),
        'kind': rnd.choice(['ssr', 'ssr', 'eph', 'autre']),
        'host': opt(rnd, ['', '  ', 'products.igs-ip.net', ' ntrip.example.org ', 'é.example', 'ssr.igs.org',
                          'IGS.ORG', 'x.products.igs-ip.net'], 0.4),
        'port': opt(rnd, [2101, 443, 0, -1, 65536, 70000, 80, 2 ** 31 - 1, -2 ** 31], 0.5),
        'mountpoint': cg.blancs(rnd, rnd.choice(['SSRA00IGS1', 'GINAN0', 'X', '', 'CLK93', cg.texte(rnd, 6)])),
        'auth_env': opt(rnd, AUTH, 0.4),
        'username': opt(rnd, ['user', '', '  ', 'Lyon', 'centipede', 'ÉTÉ', 'a:b'], 0.4),
        'password': opt(rnd, ['', 'secret', 'p:w', ' '], 0.4),
        'weight': b(reel(rnd, 1.0, 2.0)),
        'enabled': rnd.random() < 0.8,
        'failover_group': opt(rnd, ['', ' ', 'igs', ' igs ', 'é', 'cnes'], 0.4),
        'priority': rnd.choice([1, 2, 0, -1, 2 ** 31 - 1]),
        'tls': rnd.random() < 0.3,
    }


def config(rnd):
    return {
        'enabled': rnd.random() < 0.7,
        'output_mountpoint': rnd.choice([cg.SORTIE_SSR, 'GINAN0', 'X', '', f' {cg.SORTIE_SSR}']),
        'output_password': rnd.choice(['pw', '', 'é:x']),
        'update_interval_s': b(reel(rnd, 5, 10)),
        'max_clock_dev_m': b(reel(rnd, 0.3, 0.3)),
        'max_orbit_dev_m': b(reel(rnd, 0.5, 0.5)),
        'min_providers': rnd.choice([1, 0, -3, 2, 3, 2 ** 31 - 1]),
        'phase_bias_from': opt(rnd, ['IGS', 'CNES', 'ginan', '', 'eph'], 0.4),
        'provider_id': rnd.choice([0, 1, 65535, 65536, -1, 70000, 2 ** 31 - 1]),
        'solution_id': rnd.choice([0, 1, 255, 256, -1, 300]),
        'ppp_mountpoint': opt(rnd, [cg.SORTIE_SSR, ''], 0.5),
        'ppp_interval_s': b(5.0), 'ppp_log_interval_s': b(60.0), 'ppp_offset_warn_m': b(0.05),
        'ppp_ar': True, 'atmo_enabled': rnd.random() < 0.5, 'ppp_iono_constraint': False,
        'eph_enabled': True, 'eph_mountpoint': 'EPH',
        'ginan_enabled': rnd.random() < 0.5,
        'ginan_mountpoint': cg.blancs(rnd, rnd.choice(['GINAN0', 'X', '', cg.SORTIE_SSR])),
        'ginan_orbit_mountpoint': opt(rnd, ['', '  ', cg.SORTIE_SSR, f' {cg.SORTIE_SSR} ', 'X', 'GINAN0'], 0.4),
    }


def cas_calc(rnd, ca):
    env = {}
    for k in ['SSR_AUTH_IGS', 'SSR_AUTH_A1', 'SSR_AUTH_CNES', 'DATABASE_URL_X', 'SSR_AUTH_']:
        env[k] = opt(rnd, ['user:pw', 'sans-deux-points', ':', 'a:b:c', '', 'É:é', ' u : p '], 0.4)
    env['SSR_RESERVED_ACCOUNTS'] = opt(rnd, ['user', 'USER@products.igs-ip.net', 'user@igs-ip.net, centipede',
                                             ' a  b,,c ', '', 'é@é.example', 'lyon@ssr.igs.org\tuser'], 0.3)
    env['SSR_TLS_CA_FILE'] = opt(rnd, [ca, '', '/nonexistent/ca.pem'], 0.4)
    srcs = [source(rnd) for _ in range(rnd.randint(0, 4))]
    return {
        'env': env, 'caster_host': rnd.choice(['caster', '127.0.0.1', 'é']),
        'caster_port': rnd.choice([2101, 0, 65535]),
        'cfg': config(rnd), 'src': source(rnd), 'sources': srcs,
        'rms': [b(rnd.choice([0.0, 0.04, 0.05, 0.0500001, 0.1, 0.11, -0.05, float('nan'), float('inf')]
                             + [rnd.uniform(0, 0.12)])) for _ in range(4)],
        'user': cg.blancs(rnd, rnd.choice(['user', 'USER', '', 'centipede', 'é', 'lyon'])),
        'host': cg.blancs(rnd, rnd.choice(['products.igs-ip.net', 'x.igs-ip.net', 'igs-ip.net', '', 'IGS-IP.NET',
                                           'ssr.igs.org', 'é.example', 'xigs-ip.net'])),
    }


def calculs(o, c, rnd, n, dossier, rejeu=False):
    ca = str(Path(dossier) / 'ca.pem')
    Path(ca).write_bytes(b'-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n\xff')
    ecarts = 0
    compte = {}
    for _ in range(n):
        ligne = 'ssr_calc ' + cg.hx(json.dumps(cas_calc(rnd, ca)))
        a, bb = o.ask(ligne), c.ask(ligne)
        if rejeu:
            bb = calcul_du_releve(bb)
        compte[a.split(' ')[0]] = compte.get(a.split(' ')[0], 0) + 1
        if a != bb or a == 'skip':
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART ssr_calc : {bytes.fromhex(ligne.split(" ")[1]).decode()[:900]}\n  Rust {a}\n  C    {bb}')
    print(f'calculs : {n - ecarts}/{n} cas identiques ({", ".join(f"{k} {v}" for k, v in sorted(compte.items()))})')
    return ecarts


# ----------------------------------------------------------------------------- base de données

def cols(*noms):
    return "concat_ws(',', " + ', '.join(f"COALESCE(({n})::text, '~')" for n in noms) + ')'


COLS_ETAT = ['status', 'detail', 'since = updated_at', 'extract(epoch FROM last_rx_at)', 'bytes', 'frames',
             'messages', 'msg_counts', 'n_sats', 'n_orbit', 'n_clock', 'n_code_bias', 'n_phase_bias', 'n_eph',
             'age_orbit_s', 'age_clock_s', 'provider_id', 'solution_id', 'auth_present', 'clock_offset', 'rms',
             'n_used', 'n_rejected', 'active', 'crs_announced', 'crs_check', 'stale_rejected', 'older_ignored']


def etat_db(url, masque=None):
    """Tables comparées ; `masque` (service) : {identifiant de source : colonnes non comparées} et
    '*' pour toutes les sources (écritures concurrentes du lecteur et du tour de boucle)."""
    requetes = [
        "SELECT 's', source_id::text, " + ', '.join(f"COALESCE(({n})::text, '~')" for n in COLS_ETAT)
        + " FROM ssr_source_state ORDER BY source_id",
        "SELECT 'c', " + cols('status', 'detail', 'since = updated_at', 'last_combined_at IS NULL', 'n_sats',
                              'n_providers', 'n_eph', 'spread_orbit_m', 'spread_clock_m', 'messages_sent',
                              'bytes_sent', 'iod_ssr', 'sats', 'atmo') + " FROM ssr_state ORDER BY id",
        "SELECT 'd', source_id::text, " + cols('samples', 'ok_samples', 'rms_sum', 'rms_max')
        + " FROM ssr_source_daily ORDER BY source_id, day",
        "SELECT 'a', key, level, source, COALESCE(mountpoint, '~'), message, COALESCE(data::text, '~'),"
        " (resolved_at IS NULL)::text FROM alerts ORDER BY key, id",
        "SELECT 'n', canal, charge FROM notif_log ORDER BY canal, charge",
    ]
    out = []
    for q in requetes:
        lignes = cs.psql(url, q + ';', rows=True)
        if lignes and lignes[-1] and lignes[-1][-1].endswith('\n'):
            lignes[-1][-1] = lignes[-1][-1][:-1]
        out += [x for x in lignes if x != ['']]
    if masque is not None:
        for x in out:
            if x[0] != 's':
                continue
            m = set(masque.get('*', ())) | set(masque.get(x[1], ()))
            for k, n in enumerate(COLS_ETAT):
                if n in m:
                    x[2 + k] = '*'
    return out


NOMS_TABLES = {'s': 'états des sources', 'c': 'état du combiné', 'd': 'relevés quotidiens', 'a': 'alertes',
               'n': 'notifications'}
TABLES = 'ssr_sources, ssr_source_state, ssr_source_daily, ssr_state, alerts, notif_log, bases, base_atmo'


def insert_source(s):
    return ('INSERT INTO ssr_sources (id, name, kind, host, port, mountpoint, auth_env, username, password, weight,'
            ' enabled, failover_group, priority, tls) VALUES ('
            + ', '.join([str(s['id']), cs.lit(s['name']), cs.lit(s['kind']), cs.lit(s['host']), cs.lit(s['port']),
                         cs.lit(s['mountpoint']), cs.lit(s['auth_env']), cs.lit(s['username']),
                         cs.lit(s['password']), cs.lit(cs.f64(s['weight'])), cs.lit(s['enabled']),
                         cs.lit(s['failover_group']), cs.lit(s['priority']), cs.lit(s['tls'])]) + ');')


def insert_config(c):
    k = list(c.keys())
    v = []
    for x in k:
        val = c[x]
        if isinstance(val, str) and x.endswith(('_s', '_m')) and len(val) == 16:
            v.append(cs.lit(cs.f64(val)))
        else:
            v.append(cs.lit(val))
    return f"INSERT INTO ssr_config (id, {', '.join(k)}) VALUES (1, {', '.join(v)});"


def lignes_atmo(rnd, n):
    sql = []
    for i in range(n):
        mp = f'B{i}'
        slants = []
        for _ in range(rnd.randint(0, 8)):
            s = {'sat': {'sys': rnd.choice(cp.SYS[:3] + ['Gps', 'x']), 'prn': rnd.randint(1, 36)},
                 'az': rnd.uniform(0, 6.28), 'el': rnd.uniform(0.1, 1.5), 'lat_pp': rnd.uniform(0.7, 0.8),
                 'lon_pp': rnd.uniform(0.0, 0.1), 'mf': rnd.uniform(1, 3), 'stec_tecu': rnd.uniform(5, 40),
                 'sigma_tecu': rnd.uniform(0.1, 1)}
            if rnd.random() < 0.05:
                del s['mf']
            slants.append(s)
        sl = json.dumps(slants) if rnd.random() < 0.9 else rnd.choice(['{}', '[1]', 'null', '"x"', '[]'])
        sql.append(f"INSERT INTO bases (mountpoint, origin) VALUES ({cs.lit(mp)}, 'local') ON CONFLICT DO NOTHING;")
        sql.append('INSERT INTO base_atmo (mountpoint, at, t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma, slants) VALUES ('
                   f"{cs.lit(mp)}, now() - make_interval(secs => {rnd.choice([0, 10, 80, 200])}),"
                   f" {cs.lit(rnd.choice([1.4e9 + rnd.uniform(0, 1e6), 1.4e9, -0.5, 123.75]))},"
                   f" {cs.lit(rnd.uniform(43, 46))}, {cs.lit(rnd.uniform(2, 6))}, {cs.lit(rnd.uniform(0, 900))},"
                   f" 2.3, {cs.lit(rnd.uniform(0.05, 0.3))}, {cs.lit(rnd.uniform(0.001, 0.05))},"
                   f" {cs.lit(sl)}::jsonb);")
    return sql


def scenario_db(rnd):
    sql = ['SET client_min_messages = warning;', f'TRUNCATE {TABLES} CASCADE;', 'DELETE FROM ssr_config;',
           "INSERT INTO ssr_state (id, status) VALUES (1, 'init');"]
    srcs = []
    for i in range(rnd.randint(0, 5)):
        s = source(rnd, i + 1)
        s['name'] = f'{s["name"]}#{i}'
        s['kind'] = rnd.choice(['ssr', 'ssr', 'eph'])
        srcs.append(s)
        sql.append(insert_source(s))
    if rnd.random() < 0.9:
        sql.append(insert_config(config(rnd)))
    sql += lignes_atmo(rnd, rnd.randint(0, 4))
    return '\n'.join(sql), srcs


def stats(rnd):
    def u(x=1000):
        return str(rnd.choice([0, 1, rnd.randint(0, x), 2 ** 63 - 1, 2 ** 63 + 5, 2 ** 64 - 1, 2 ** 31, 2 ** 32 + 3]))
    return {
        'bytes': u(), 'frames': u(), 'messages': u(),
        'msg_counts': [[rnd.choice([1019, 1046, 4076, 1300, 0, 65535, 1060]), u()] for _ in range(rnd.randint(0, 4))],
        'n_sats': u(40), 'n_orbit': u(40), 'n_clock': u(40), 'n_code_bias': u(40), 'n_phase_bias': u(40),
        'n_eph': u(40),
        'age_orbit_s': None if rnd.random() < 0.3 else b(reel(rnd, 5, 5)),
        'age_clock_s': None if rnd.random() < 0.3 else b(reel(rnd, 5, 5)),
        'provider_id': opt(rnd, [0, 1, 65535]), 'solution_id': opt(rnd, [0, 255]),
        'last_rx_ms': rnd.choice([0, -1, 1_800_000_000_000, 1_700_000_000_123, 2 ** 53, -2 ** 40]),
        'crs_announced': opt(rnd, ['IGS20', 'ETRS89', '', 'é"']), 'crs_check': opt(rnd, ['ok', 'different', 'inconnu']),
        'stale_rejected': u(), 'older_ignored': u(),
    }


def etat_combine(rnd):
    sats = [{'sat': f'G{rnd.randint(1, 32):02d}', 'n': rnd.randint(1, 4), 'spread_orbit': rnd.choice([0.0, 0.1, 1e-7, 3.5]),
             'spread_clock': rnd.uniform(0, 1), 'iode': rnd.randint(0, 1023)} for _ in range(rnd.randint(0, 4))]
    atmo = rnd.choice([None, json.dumps({'n_stations': 0, 'detail': 'aucune'}), json.dumps({'vtec_tecu': 12.5e-3,
                                                                                         'x': [1, 2.0, -0.0]})])
    return {'n_sats': str(rnd.randint(0, 40)), 'n_providers': str(rnd.randint(0, 5)),
            'n_eph': str(rnd.choice([0, 30, 2 ** 31 + 1, 2 ** 64 - 1])),
            'spread_orbit_m': b(reel(rnd, 0.1, 0.1)), 'spread_clock_m': b(reel(rnd, 0.1, 0.1)),
            'messages_sent': str(rnd.choice([0, 5, 2 ** 63 + 1])), 'bytes_sent': str(rnd.randint(0, 10 ** 6)),
            'iod_ssr': rnd.randint(0, 15), 'sats': json.dumps(sats), 'atmo': atmo}


def operations(rnd, srcs):
    ids = [s['id'] for s in srcs] + [999]
    ops = []
    now = 1_800_000_000_000
    for _ in range(rnd.randint(1, 14)):
        k = rnd.random()
        sid = rnd.choice(ids)
        if k < 0.08:
            ops.append({'op': 'config'})
        elif k < 0.16:
            ops.append({'op': 'sources', 'enabled_only': rnd.random() < 0.5})
        elif k < 0.3:
            ops.append({'op': 'status', 'id': sid, 'status': rnd.choice(['up', 'down', 'connecting', 'reserved']),
                        'detail': opt(rnd, ['refus', '', 'é'])})
        elif k < 0.5:
            s = next((x for x in srcs if x['id'] == sid), None) or source(rnd, sid)
            ops.append({'op': 'stats', 'src': s, 'status': rnd.choice(['up', 'silent', 'down']), 'stats': stats(rnd)})
        elif k < 0.7:
            now += rnd.choice([0, 1000, 59_000, 60_000, 3_600_000])
            ops.append({'op': 'comparaison', 'id': sid, 'now_ms': now,
                        'offsets': [[rnd.choice(['GPS', 'GAL', 'GLO', 'BDS', 'QZS']), b(reel(rnd, 0, 0.3))]
                                    for _ in range(rnd.randint(0, 3))],
                        'rms': [b(reel(rnd, 0.05, 0.06)) for _ in range(4)],
                        'n_used': rnd.randint(0, 30), 'n_rejected': rnd.randint(0, 3),
                        'n_compared': rnd.choice([0, 1, 25])})
        elif k < 0.85:
            ops.append({'op': 'state', 'status': rnd.choice(['publishing', 'waiting', 'error', 'disabled']),
                        'detail': opt(rnd, ['aucune source', '']), 'st': None if rnd.random() < 0.3 else etat_combine(rnd)})
        elif k < 0.93:
            ops.append({'op': 'atmo', 'max_age': b(rnd.choice([90.0, 30.0, 1e9, 0.0, -1.0]))})
        else:
            ops.append({'op': 'active', 'ids': rnd.sample(ids, rnd.randint(0, len(ids)))})
    return ops


def preparer_bases(o, noms, rejeu=False, hubctl=None):
    """`rejeu` : gel rejoué sans le Rust ; la base du Rust (la première) n'existe pas (BASE_ABSENTE),
    celle du C reçoit le schéma de mh-hubctl migrate."""
    base_url = os.environ['MH_PUB_DB_URL']
    if rejeu:
        noms = noms[1:]
    cs.psql(base_url, ''.join(f'CREATE DATABASE {n};' for n in noms))
    urls = [BASE_ABSENTE] if rejeu else []
    for nm in noms:
        u = cs.url_db(base_url, nm)
        if rejeu:
            migrer_c(u, hubctl)
        else:
            # schéma posé par l'oracle lui-même (hors gel : rien à comparer, adresse du passage)
            rep = (o.prog if isinstance(o, RustFige) else o).ask('ginan_migrer ' + cg.hx(u))
            if rep != 'ok':
                sys.exit(f'migration : {rep}')
        cs.psql(u, cp.NOTIF + f'ALTER DATABASE {nm} SET search_path = public, pg_catalog;')
        urls.append(u)
    return urls


def base_de_donnees(o, c, rnd, n, gel=None, hubctl=None):
    """`o` : oracle, ou RustFige (gel) ; au rejeu, ni oracle ni base du côté Rust."""
    rejeu = gel is not None and not gel.enregistrer
    ur, uc = preparer_bases(o, ['ssr_rust', 'ssr_c'], rejeu, hubctl)
    if gel:
        o.valeurs = {ur: 'base'}
    ecarts = 0
    sortes, compte = {}, {}
    for i in range(n):
        sql, srcs = scenario_db(rnd)
        if not rejeu:
            cs.psql(ur, sql)
        cs.psql(uc, sql)
        ops = operations(rnd, srcs)
        env = {'SSR_AUTH_IGS': opt(rnd, ['u:p', 'x']), 'SSR_AUTH_A1': opt(rnd, ['a:b'])}
        ra = o.ask('ssr_db ' + cg.hx(json.dumps({'env': env, 'url': ur, 'ops': ops})))
        rc = c.ask('ssr_db ' + cg.hx(json.dumps({'env': env, 'url': uc, 'ops': ops})))
        e = []
        if ra == 'skip' or ra != rc:
            e.append(f'réponses :\n  Rust {ra[:600]}\n  C    {rc[:600]}')
            if ra.startswith('ok ') and rc.startswith('ok '):
                for x, y, op in zip(ra.split(' ')[1:], rc.split(' ')[1:], ops):
                    if x != y:
                        dx = bytes.fromhex(x).decode() if x != '-' else ''
                        dy = bytes.fromhex(y).decode() if y != '-' else ''
                        e.append(f'  première différence ({json.dumps(op)[:400]}) :\n    Rust {dx[:900]}\n    C    {dy[:900]}')
                        break
        else:
            for op, x in zip(ops, ra.split(' ')[1:]):
                t = bytes.fromhex(x).decode() if x != '-' else ''
                cle = op['op'] + ':' + t.split(' ')[0]
                sortes[cle] = sortes.get(cle, 0) + 1
        er = releve_rust(gel, cle_de('ssr_db_tables', i), lambda: etat_db(ur), {ur: 'base'})
        ec = forme(sans_valeurs(etat_db(uc), {uc: 'base'}))
        for x in er:
            compte[NOMS_TABLES[x[0]]] = compte.get(NOMS_TABLES[x[0]], 0) + 1
        if er != ec:
            diff = [(a, bb) for a, bb in zip(er, ec) if a != bb][:3]
            e.append(f'tables ({len(er)} / {len(ec)} lignes) : {diff}')
        if e:
            ecarts += 1
            if ecarts <= 10:
                print(f'ÉCART scénario base {i} : {json.dumps(ops)[:600]}\n' + '\n'.join(e))
    print(f'base : {n - ecarts}/{n} scénarios identiques')
    print('opérations : ' + ', '.join(f'{k} {v}' for k, v in sorted(sortes.items())))
    print('tables (Rust, cumul des scénarios) : ' + ', '.join(f'{k} {v}' for k, v in sorted(compte.items())))
    return ecarts


# ----------------------------------------------------------------------------- faux caster

class FauxCaster:
    """Caster d'essai sur 127.0.0.1. GET : point de montage « ouvert » (200, puis les données que le
    banc livre), « refusé » (401) ou inconnu (table des sources). POST : publication acceptée, sauf
    point de montage refusé (401) ; octets reçus notés (transfert par blocs décodé)."""

    def __init__(self):
        self.lock = threading.Lock()
        self.ouverts, self.refuses = set(), set()
        self.publies = {}          # mountpoint → octets
        self.requetes = []
        self.lu = {}               # mountpoint → [octets publiés pour lui]
        self.conn = {}             # mountpoint → (socket, nombre de morceaux déjà livrés)
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(64)
        self.port = self.s.getsockname()[1]
        self.toutes = []
        self.arret = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.arret:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self.toutes.append(c)
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            d = b''
            while b'\r\n\r\n' not in d and len(d) < 16384:
                x = c.recv(1)
                if not x:
                    return
                d += x
            lignes = d.decode('latin-1').split('\r\n')
            meth, chemin = lignes[0].split(' ')[0], lignes[0].split(' ')[1]
            ent = []
            for l in lignes[1:]:
                if ':' in l:
                    k, v = l.split(':', 1)
                    if k.strip().lower() != 'host':
                        ent.append((k.strip().lower(), v.strip()))
            mp = chemin.lstrip('/')
            with self.lock:
                self.requetes.append((meth, chemin, sorted(ent)))
            if meth == 'GET':
                if mp in self.refuses:
                    c.sendall(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
                    return
                if mp not in self.ouverts:
                    c.sendall(b'SOURCETABLE 200 OK\r\n\r\nENDSOURCETABLE\r\n')
                    return
                c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n\r\n')
                with self.lock:
                    self.conn[mp] = [c, 0]
                try:
                    while c.recv(4096):
                        pass
                except OSError:
                    pass
            elif meth == 'POST':
                if mp in self.refuses:
                    c.sendall(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
                    return
                c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
                f = c.makefile('rb')
                while True:
                    ligne = f.readline()
                    if not ligne:
                        return
                    n = int(ligne.strip().split(b';')[0] or b'0', 16)
                    if n == 0:
                        return
                    dd = f.read(n)
                    f.read(2)
                    with self.lock:
                        self.publies.setdefault(mp, bytearray()).extend(dd)
        except (OSError, ValueError, IndexError):
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def connecte(self, mp):
        with self.lock:
            return mp in self.conn

    def livrer(self, mp, morceaux):
        """Envoie à la connexion ouverte de `mp` les morceaux pas encore livrés."""
        with self.lock:
            cn = self.conn.get(mp)
            if not cn:
                return
            for m in morceaux[cn[1]:]:
                try:
                    cn[0].sendall(m)
                except OSError:
                    return
            cn[1] = len(morceaux)

    def oublier(self, mp):
        with self.lock:
            cn = self.conn.pop(mp, None)
        if cn:
            try:
                cn[0].shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def bilan(self):
        with self.lock:
            req = sorted((m, p, tuple(tuple(x) for x in e)) for m, p, e in self.requetes)
            pub = {k: bytes(v) for k, v in self.publies.items()}
            self.requetes, self.publies = [], {}
        return req, pub

    def fermer(self):
        self.arret = True
        self.s.close()
        for c in list(self.toutes):
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


# ----------------------------------------------------------------------------- écart voulu avec le Rust

def sans_bascule_solitaire(lignes, srcs):
    """Tables du Rust figé, sans l'alerte « bascule dans le groupe » d'une source seule dans son groupe : aucune
    autre source ne peut la relayer, il n'y a donc pas de bascule, et le C n'annonce rien (ssr_service.c,
    suivre_bascules ; éprouvé par tests/test_alertes_sources.c). L'alerte et sa notification partent ensemble, au
    texte exact ; un groupe d'au moins deux sources reste comparé tel quel. Rend (lignes, alertes retirées)."""
    groupes = {}
    for s in srcs:
        if s['kind'] == 'ssr':
            groupes.setdefault((s['groupe'] or '').strip() or f'#{s["id"]}', []).append(s['name'])
    retirees = 0
    for g, noms in groupes.items():
        if len(noms) != 1:
            continue
        cle, texte = f'ssr:failover:{g}', f'source SSR {noms[0]} hors service : bascule dans le groupe {g}'
        alerte = ['a', cle, 'warning', 'ssr', '~', texte, '~', 'true']
        notif = ['n', 'hub_events', json.dumps({'key': cle, 'level': 'warning', 'message': texte, 'mountpoint': None,
                                                'source': 'ssr', 'type': 'alert'}, ensure_ascii=False, separators=(',', ':'))]
        if lignes.count(alerte) == 1 and lignes.count(notif) == 1:
            lignes = [x for x in lignes if x not in (alerte, notif)]
            retirees += 1
    return lignes, retirees


def essai():
    def src(i, nom_src, groupe, genre='ssr'):
        return {'id': i, 'name': nom_src, 'groupe': groupe, 'kind': genre}

    def bascule(nom_src, g, niveau='warning'):
        t = f'source SSR {nom_src} hors service : bascule dans le groupe {g}'
        return [['a', f'ssr:failover:{g}', niveau, 'ssr', '~', t, '~', 'true'],
                ['n', 'hub_events', f'{{"key":"ssr:failover:{g}","level":"{niveau}","message":"{t}","mountpoint":null,'
                                    '"source":"ssr","type":"alert"}']]
    autre = ['a', 'ssr:publish', 'warning', 'ssr', 'HUB0', 'x', '~', 'true']
    seule, deux = [src(10, 'é', None), src(1, 'eph', None, 'eph')], [src(10, 'é', 'g'), src(11, 'b', ' g ')]
    a, n = bascule('é', '#10')
    assert sans_bascule_solitaire([a, autre, n], seule) == ([autre], 1)
    a2, n2 = bascule('é', 'g')
    assert sans_bascule_solitaire([a2, autre, n2], [src(10, 'é', 'g'), src(11, 'b', 'h')]) == ([autre], 1)
    # tout le reste demeure : source relayée, alerte ou notification sans l'autre, texte, niveau ou état différents
    for lignes, srcs in (([a2, autre, n2], deux), ([a, autre], seule), ([autre, n], seule), ([a, a, n], seule),
                         (bascule('b', '#10'), seule), (bascule('é', '#11'), seule), (bascule('é', '#10', 'info'), seule),
                         ([a[:-1] + ['false'], n], seule), ([autre], seule)):
        assert sans_bascule_solitaire(lignes, srcs) == (lignes, 0), lignes


# ----------------------------------------------------------------------------- service

T0_MS = 1793440830000   # 2026-10-31T10:00:30Z : le monde simulé commence à 10:00


class Flux:
    """Données d'essai (commande ssr_flux de l'oracle), gardées par paramètres."""

    def __init__(self, o):
        self.o, self.memo = o, {}

    def __call__(self, **p):
        k = json.dumps(p, sort_keys=True)
        if k not in self.memo:
            r = self.o.ask('ssr_flux ' + cg.hx(k))
            if not r.startswith('ok '):
                sys.exit(f'ssr_flux : {r[:300]} ({k})')
            h = r[3:]
            self.memo[k] = b'' if h == '-' else bytes.fromhex(h)
        return self.memo[k]


def coupe(rnd, d):
    """Découpe les octets en morceaux (trames à cheval sur deux lectures)."""
    out, i = [], 0
    while i < len(d):
        n = rnd.choice([7, 100, 1000, 5000, len(d)])
        out.append(d[i:i + n])
        i += n
    return out


def scenario_service(rnd, k):
    """Un scénario : sources, réglages, phases (heures, données livrées, modifications)."""
    n_ssr = rnd.randint(1, 4)
    groupes = rnd.choice([[None] * 4, ['igs', 'igs', None, None], ['g', 'g', 'g', 'h'], [None, 'x', 'x', None]])
    srcs = []
    if rnd.random() < 0.9:
        srcs.append({'id': 1, 'name': 'eph', 'kind': 'eph', 'mp': 'EPH1', 'refus': False, 'crs': None,
                     'groupe': None, 'priorite': 1, 'poids': 1.0, 'distant': False, 'reserve': False,
                     'fmt': 'igs', 'sigma': 0.0, 'outlier': False, 'eph': True, 'muette_des': None})
    for i in range(n_ssr):
        ginan = rnd.random() < 0.15
        srcs.append({
            'id': 10 + i, 'name': 'ginan' if ginan and not any(x['name'] == 'ginan' for x in srcs) else rnd.choice(['IGS', 'CNES', 'ESA', 'GFZ', 'é ssr']) + str(i),
            'kind': 'ssr', 'mp': f'SSR{i}', 'refus': rnd.random() < 0.1,
            'crs': rnd.choice([None, None, 'IGS20', 'ITRF2020', 'ETRS89', 'zzz']),
            'groupe': groupes[i], 'priorite': rnd.choice([1, 2, 3]),
            'poids': rnd.choice([1.0, 1.0, 2.0, 0.0, -1.0]), 'distant': rnd.random() < 0.2,
            'reserve': rnd.random() < 0.08, 'fmt': rnd.choice(['igs', 'igs', 'rtcm']),
            'sigma': rnd.choice([0.0, 0.01, 0.03]), 'outlier': rnd.random() < 0.2,
            'eph': rnd.random() < 0.15 or not srcs, 'muette_des': rnd.choice([None, None, None, 2, 3]),
            'prov': rnd.choice([0, 1, 7]), 'sol': rnd.choice([0, 3]), 'drop': rnd.choice([0.0, 0.0, 0.2]),
        })
    cfg = config(rnd)
    cfg.update({
        'enabled': True, 'output_mountpoint': rnd.choice(['HUB0', 'HUB0', 'REFUS']),
        'update_interval_s': b(rnd.choice([1.0, 5.0, 10.0, 15.0, 0.5])),
        'max_clock_dev_m': b(rnd.choice([0.3, 0.1, 1.0])), 'max_orbit_dev_m': b(rnd.choice([0.5, 0.2])),
        'min_providers': rnd.choice([1, 1, 2]),
        'phase_bias_from': rnd.choice([None, srcs[-1]['name'], 'absent']),
        'provider_id': rnd.choice([0, 70000]), 'solution_id': rnd.choice([0, 256]),
        'ginan_mountpoint': rnd.choice(['GINAN0', 'SSR1']),
        'ginan_orbit_mountpoint': rnd.choice([None, '', 'HUB0']),
    })
    phases = []
    for p in range(rnd.randint(3, 7)):
        modif = []
        r = rnd.random()
        if p and r < 0.15:
            s = rnd.choice(srcs)
            modif.append(('poids', s['id'], rnd.choice([0.5, 3.0])))
        elif p and r < 0.22:
            modif.append(('mdp', None, rnd.choice(['autre', 'pw'])))
        elif p and r < 0.27:
            s = rnd.choice(srcs)
            modif.append(('arret', s['id'], None))
        avance = rnd.choice([10_000, 10_000, 10_000, 5_000, 30_000, 1_000])
        phases.append({'avance': avance, 'modif': modif})
    if rnd.random() < 0.3:
        phases.append({'avance': 10_000, 'modif': [('off', None, None)]})
    atmo = cfg['atmo_enabled'] and rnd.random() < 0.7
    return {'srcs': srcs, 'cfg': cfg, 'phases': phases, 'atmo': atmo, 'seed': rnd.choice([1, 2]),
            'silent_after': rnd.choice(['60', '10', '45'])}


def sql_service(sc, port, rnd_atmo):
    sql = ['SET client_min_messages = warning;', f'TRUNCATE {TABLES} CASCADE;', 'DELETE FROM ssr_config;',
           "INSERT INTO ssr_state (id, status) VALUES (1, 'init');", insert_config(sc['cfg'])]
    for s in sc['srcs']:
        sql.append(insert_source({
            'id': s['id'], 'name': s['name'], 'kind': s['kind'], 'host': '127.0.0.1' if s['distant'] else None,
            'port': port if s['distant'] else None, 'mountpoint': s['mp'],
            'auth_env': 'SSR_AUTH_RES' if s['reserve'] else None,
            'username': 'u' if s['id'] % 2 else None, 'password': 'p' if s['id'] % 2 else None,
            'weight': b(s['poids']), 'enabled': True, 'failover_group': s['groupe'], 'priority': s['priorite'],
            'tls': False}))
    if sc['atmo']:
        sql += rnd_atmo
    return '\n'.join(sql)


def reservee(s):
    """Compte réservé effectif : identifiants de la ligne (sources impaires) d'abord, sinon
    SSR_AUTH_RES (ssr::Source::effective_username)."""
    return s['reserve'] and s['id'] % 2 == 0


def donnees_phase(flux, sc, s, p, t_ms):
    """Octets d'une source pour la phase p (époque SSR : 2 s avant l'heure de la phase)."""
    if s['muette_des'] is not None and p >= s['muette_des']:
        return b''
    d = b''
    if p == 0 and s['eph']:
        d += flux(seed=sc['seed'], t=b(t_ms / 1000.0), eph=True, ssr=False, fmt='igs', prov=0, sol=0, iod=1, pseed=0,
                  sigma=b(0.0), outlier=False, drop=b(0.0), crs=None)
    if s['kind'] == 'ssr':
        d += flux(seed=sc['seed'], t=b((t_ms - 2000) / 1000.0), eph=False, ssr=True,
                  fmt=s['fmt'], prov=s['prov'], sol=s['sol'], iod=(p % 15) + 1, pseed=s['id'] * 1000 + p,
                  sigma=b(s['sigma']), outlier=s['outlier'], drop=b(s['drop']),
                  crs=s['crs'] if p == 0 else None)
    return d


class Cote:
    """Un programme (oracle Rust ou C), sa base et son faux caster."""

    def __init__(self, prog, url, nom, caster=None):
        self.prog, self.url, self.nom = prog, url, nom
        self.caster = caster or FauxCaster()
        self.morceaux = {}

    def phase(self, ops):
        r = self.prog.ask('ssr_phase ' + cg.hx(json.dumps({'ops': ops})))
        if not r.startswith('ok'):
            return [r]
        return [bytes.fromhex(x).decode() if x != '-' else '' for x in r.split(' ')[1:]]


def service(o, c, rnd, n, gel=None, hubctl=None):
    """`o` : oracle, ou RustFige (gel) ; au rejeu, ni oracle, ni base, ni faux caster du côté Rust."""
    rejeu = gel is not None and not gel.enregistrer
    ur, uc = preparer_bases(o, ['ssr_svc_rust', 'ssr_svc_c'], rejeu, hubctl)
    flux = Flux(o)
    cotes = [Cote(o, ur, 'Rust', CasterAbsent() if rejeu else None), Cote(c, uc, 'C')]
    # valeurs propres au passage, du côté Rust : adresse de sa base, port de son faux caster
    # (tel qu'il paraît dans l'environnement donné à ssr_debut)
    valeurs = {ur: 'base', f'"CASTER_PORT": "{cotes[0].caster.port}"': 'port'}
    if gel:
        o.valeurs = valeurs
    ecarts = 0
    compte = {}
    for k in range(n):
        sc = scenario_service(rnd, k)
        atmo_sql = lignes_atmo(rnd, rnd.randint(1, 5))
        e = []
        for cote in cotes:
            cote.morceaux = {}
            cote.caster.ouverts = {s['mp'] for s in sc['srcs'] if not s['refus']}
            cote.caster.refuses = {s['mp'] for s in sc['srcs'] if s['refus']} | {'REFUS'}
            cote.caster.bilan()
            if cote.url != BASE_ABSENTE:
                cs.psql(cote.url, sql_service(sc, cote.caster.port, atmo_sql))
            env = {'DATABASE_URL': cote.url, 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(cote.caster.port),
                   'ALERT_SILENT_AFTER_S': sc['silent_after'], 'SSR_AUTH_RES': 'reserve:pw',
                   'SSR_RESERVED_ACCOUNTS': 'reserve'}
            r = cote.prog.ask('ssr_debut ' + cg.hx(json.dumps({'env': env})))
            if r != 'ok':
                e.append(f'{cote.nom} : ssr_debut {r}')
        t = T0_MS
        actives = {s['id']: s for s in sc['srcs']}
        t_stats = None             # dernier tour de statistiques (toutes les 10 s, dès le premier pas)
        stable = set()             # sources dont l'état en base a été réécrit après leur démarrage
        qref = (set(), set())      # requêtes vers les points de montage refusés
        attente = []               # modifications pas encore relues par le service
        for p, ph in enumerate(sc['phases']):
            t += ph['avance']
            for (quoi, sid, val) in ph['modif']:
                for cote in (x for x in cotes if x.url != BASE_ABSENTE):
                    if quoi == 'poids':
                        cs.psql(cote.url, f'UPDATE ssr_sources SET weight = {val} WHERE id = {sid};')
                    elif quoi == 'mdp':
                        cs.psql(cote.url, f"UPDATE ssr_config SET output_password = '{val}';")
                    elif quoi == 'arret':
                        cs.psql(cote.url, f'UPDATE ssr_sources SET enabled = false WHERE id = {sid};')
                    elif quoi == 'off':
                        cs.psql(cote.url, 'UPDATE ssr_config SET enabled = false;')
                attente.append((quoi, sid))
            # Configuration et sources relues toutes les 10 s (dès le premier pas, comme les
            # statistiques) : une modification ne prend effet qu'au tour de relecture suivant.
            tour = t_stats is None or t - t_stats >= 10_000
            relancees = set()
            if tour:
                t_stats = t
                for quoi, sid in attente:
                    if quoi == 'arret':
                        actives.pop(sid, None)
                    elif quoi == 'off':
                        actives = {}
                    if quoi in ('poids', 'arret'):
                        relancees.add(sid)
                attente = []
                # source relancée ou arrêtée : sa connexion se ferme, la suivante repart du début
                for cote in cotes:
                    for sid in relancees:
                        s = next(x for x in sc['srcs'] if x['id'] == sid)
                        cote.caster.oublier(s['mp'])
            rep = {}
            for cote in cotes:
                rep[cote.nom] = cote.phase([{'op': 'heure', 'ms': t}, {'op': 'pas'}])
            # données de la phase, livrées après le tour de boucle (lues avant le suivant)
            for s in sc['srcs']:
                d = donnees_phase(flux, sc, s, p, t)
                if d:
                    m = coupe(rnd, d)
                    for cote in cotes:
                        cote.morceaux.setdefault(s['mp'], []).extend(m)
            st = {str(s['id']): ('reserved' if reservee(s) else 'down' if s['refus'] else 'up')
                  for s in actives.values()}
            for cote in cotes:
                r1 = cote.phase([{'op': 'attendre', 'status': st}])
                for s in actives.values():
                    if not s['refus'] and not reservee(s):
                        cote.caster.livrer(s['mp'], cote.morceaux.get(s['mp'], []))
                octets = {str(s['id']): sum(len(x) for x in cote.morceaux.get(s['mp'], []))
                          for s in actives.values() if not s['refus'] and not reservee(s)}
                r2 = cote.phase([{'op': 'attendre', 'bytes': octets, 'status': st}, {'op': 'etat'}])
                rep[cote.nom] += r1 + r2
            ra, rc = rep['Rust'], rep['C']
            for x in ra:
                compte['réponse:' + x.split(' ')[0]] = compte.get('réponse:' + x.split(' ')[0], 0) + 1
            if ra != rc or any(x.startswith(('timeout', 'skip')) for x in ra + rc):
                e.append(f'phase {p} : réponses\n  Rust {ra}\n  C    {rc}')
            # écritures concurrentes : l'heure de changement d'état (since) toujours ; à la première
            # phase, l'état écrit par le tour de boucle ou par le lecteur qui démarre ; pour une
            # source refusée, sa reconnexion (2 s plus tard) réécrit état et détail.
            # Le lecteur écrit « connecting » à son démarrage, en même temps que le tour de
            # statistiques du même pas : état et détail ne sont comparés qu'après un tour de
            # statistiques ultérieur.
            if p and tour:
                stable |= {s['id'] for s in sc['srcs']}
            stable -= relancees
            masque = {'*': ['since = updated_at']}
            for s in sc['srcs']:
                if s['refus'] or s['id'] not in stable:
                    masque[str(s['id'])] = ['status', 'detail']
            # côté Rust : tables, requêtes et octets reçus par son faux caster (relevés ensemble)
            er, (qa, pa) = releve_rust(gel, cle_de('ssr_phase_releve', k, p),
                                       lambda: [etat_db(ur, masque), cotes[0].caster.bilan()], valeurs)
            er, retirees = sans_bascule_solitaire(er, sc['srcs'])
            if retirees:
                compte['écart voulu, phases sans annonce de bascule'] = compte.get('écart voulu, phases sans annonce de bascule', 0) + 1
            ec = forme(sans_valeurs(etat_db(uc, masque), {uc: 'base'}))
            qc, pc = forme(cotes[1].caster.bilan())
            for x in er:
                compte[NOMS_TABLES[x[0]]] = compte.get(NOMS_TABLES[x[0]], 0) + 1
                if x[0] == 'c':
                    cle = 'combiné:' + x[1].split(',')[0]
                    compte[cle] = compte.get(cle, 0) + 1
            if er != ec:
                diff = [(a, bb) for a, bb in zip(er, ec) if a != bb][:3]
                e.append(f'phase {p} : tables ({len(er)} / {len(ec)} lignes) : {diff}')
            # une source refusée réessaie selon l'horloge réelle (2 s, 4 s…) : ses requêtes sont
            # comparées sans leur nombre, sur tout le scénario
            refuses = cotes[1].caster.refuses
            qref[0].update(json.dumps(x) for x in qa if x[1].lstrip('/') in refuses)
            qref[1].update(json.dumps(x) for x in qc if x[1].lstrip('/') in refuses)
            qa, qc = ([x for x in q if x[1].lstrip('/') not in refuses] for q in (qa, qc))
            compte['requêtes'] = compte.get('requêtes', 0) + len(qa)
            compte['octets publiés'] = compte.get('octets publiés', 0) + sum(taille(x) for x in pa.values())
            if qa != qc:
                e.append(f'phase {p} : requêtes au caster\n  Rust {qa[:6]}\n  C    {qc[:6]}')
            if pa != pc:
                e.append(f'phase {p} : publication\n  Rust { {m: v.hex()[:200] for m, v in pa.items()} }'
                         f'\n  C    { {m: v.hex()[:200] for m, v in pc.items()} }')
            if e:
                if rejeu:   # les demandes suivantes, décalées, seraient « absentes du gel » : dire l'écart et s'arrêter
                    sys.exit(f'ÉCART scénario du service {k} :\n' + '\n'.join(x[:4000] for x in e))
                break
        if not e and qref[0] != qref[1]:
            e.append(f'requêtes refusées\n  Rust {sorted(qref[0])}\n  C    {sorted(qref[1])}')
        for cote in cotes:
            r = cote.prog.ask('ssr_fin -')
            if r != 'ok':
                e.append(f'{cote.nom} : ssr_fin {r}')
            for s in sc['srcs']:
                cote.caster.oublier(s['mp'])
        if e:
            ecarts += 1
            if ecarts <= 5:
                print(f'ÉCART scénario du service {k} : {json.dumps(sc)[:1500]}\n' + '\n'.join(x[:3000] for x in e))
    for cote in cotes:
        cote.caster.fermer()
    print(f'service : {n - ecarts}/{n} scénarios identiques')
    print('cumul (Rust) : ' + ', '.join(f'{k} {v}' for k, v in sorted(compte.items())))
    return ecarts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--heure', required=True, help='tools/heure_figee.c compilé (LD_PRELOAD de l\'oracle)')
    ap.add_argument('--cas', type=int, default=3000)
    ap.add_argument('--scenarios', type=int, default=12)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    ap.add_argument('--hubctl', help='mh-hubctl (schéma de la base du C au rejeu ; défaut build/mh-hubctl-san)')
    args = ap.parse_args()
    essai()
    gel = Gel(args.gel) if args.gel else None
    rejeu = gel is not None and not gel.enregistrer
    if rejeu:
        cg.SORTIE_SSR = SORTIE_DU_RELEVE
    rnd = random.Random(args.graine)
    for k, v in ENV_FIXE.items():
        os.environ[k] = v
    os.environ['DATABASE_URL'] = os.environ.get('MH_PUB_DB_URL', 'postgres://127.0.0.1/x')
    o = cg.Prog(['env', 'LD_PRELOAD=' + str(Path(args.heure).resolve()), args.oracle]) \
        if gel is None or gel.enregistrer else None
    if gel:
        o = RustFige(gel, o)
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
        if args.valgrind else []
    c = cg.Prog(vg + [str(Path(args.c).resolve()), 'oracle'])
    with tempfile.TemporaryDirectory() as d:
        if gel:
            o.valeurs = {d: 'racine'}
        ecarts = calculs(o, c, rnd, args.cas, d, rejeu)
    if args.scenarios:
        ecarts += base_de_donnees(o, c, rnd, args.scenarios * 10, gel, args.hubctl)
        ecarts += service(o, c, rnd, args.scenarios, gel, args.hubctl)
    o.close()
    code = c.close()
    if code != 0:
        ecarts += 1
        print(f'ÉCART : le programme C ne s\'est pas arrêté proprement (valgrind ou ASan), code {code}')
    defauts = gel.fin() if gel else []
    for x in defauts:
        print('DÉFAUT ' + x)
    print(f'TOTAL : {args.cas} cas, {args.scenarios * 10} scénarios de base et {args.scenarios} du service,'
          f' {ecarts} écarts')
    sys.exit(1 if ecarts or defauts else 0)


if __name__ == '__main__':
    main()
