#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""ginan::sync (Rust, oracle-gnss) et mh_ginan_sync (C, mh-service-cli) comparés sur PostgreSQL.

Lancé par tools/base_jetable.sh (grappe jetable sur 127.0.0.1, MH_PUB_DB_URL). Deux bases neuves
(une par programme) reçoivent le schéma du hub (db::migrate du Rust), puis, pour chaque scénario
tiré (graine fixe), les MÊMES lignes : réglages (ssr_config), bases données ou non à Ginan
(identifiants déjà pris, antennes, repères, points de référence, métadonnées de station), source
« ginan » déjà déclarée ou non, sessions du flux de Ginan (en cours, close depuis peu ou depuis
longtemps), état et alerte précédents. Chaque programme fait une génération (deux pour certains
scénarios : fichiers inchangés, première écriture gardée) dans son propre dossier ; un ANTEX tiré
parmi quelques fichiers.

Comparés : le rapport (serde_json du Report, au caractère près, dossier remplacé par « DIR ») ;
après chaque génération, les tables bases (identifiants Ginan), ssr_sources, ginan_state (sans
les heures : written_at présent ou non) et alerts (sans les heures : close ou non) ; les fichiers
du dossier (contenu et droits). Une erreur (Err du Rust) est comparée par sa sorte seulement :
le texte d'une erreur de la base vient de sqlx d'un côté, de libpq de l'autre.

Les heures des sessions et de l'état précédent sont écrites en clair, loin du seuil de 30 min de
l'alerte (l'heure courante sert au calcul des deux côtés).

    tools/base_jetable.sh python3 -I tools/compare_ginan_sync.py --oracle …/hub-gnss-oracle --c build/mh-service-san

Sortie du Rust (étape 7) : avec --gel, le côté Rust de chaque génération (rapport, tables de sa base
après la génération, fichiers de son dossier) vient du gel (tools/rust_fige.py) : enregistré avec
l'oracle (RUST_FIGE_ENREGISTRER=1), rejoué sans lui. L'heure est alors figée des deux côtés
(--heure : tools/heure_figee.c, MH_HEURE_FIGEE_MS = HEURE_GEL) et l'heure « courante » des scénarios
est HEURE_GEL : sans cela, les lignes posées (heures des sessions) changeaient à chaque passage. Au
rejeu, la base du C reçoit le schéma de mh-hubctl migrate (tools/rust_fige.migrer_c). Le relevé date
d'avant le changement de nom du logiciel : les scénarios reprennent le point de montage d'office de ce
moment, et le nom écrit par le C dans stations.yaml et secret.yaml est ramené au sien (compare_gnss_sim.py).
"""
import argparse
import json
import math
import os
import random
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.parse import urlsplit, urlunsplit

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
from compare_gnss_sim import SORTIE_DU_RELEVE, ginan_du_releve  # noqa: E402
from rust_fige import Gel, cle_de, forme, migrer_c, sans_valeurs  # noqa: E402

# Heure figée des passages avec --gel (17/12/2026 12:00:00 UTC) : celle des deux programmes
# (heure_figee.so) et l'heure « courante » des scénarios.
HEURE_GEL = 1797508800.0


def psql_bin():
    pg = os.environ.get('PG_BIN') or sorted(Path('/usr/lib/postgresql').glob('*/bin'),
                                            key=lambda p: int(p.parent.name))[-1]
    return str(Path(pg) / 'psql')


PSQL = psql_bin()


def psql(url, sql, rows=False):
    r = subprocess.run([PSQL, url, '-X', '-q', '-v', 'ON_ERROR_STOP=1', '-At', '-F', '\x1f', '-R', '\x1e'],
                       input=sql, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f'psql : {r.stderr.strip()}\n{sql[:2000]}')
    if rows:
        return [ligne.split('\x1f') for ligne in r.stdout.split('\x1e') if ligne != '']
    return r.stdout


def lit(v):
    if v is None:
        return 'NULL'
    if isinstance(v, bool):
        return 'true' if v else 'false'
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        if math.isnan(v):
            return "'NaN'::float8"
        if math.isinf(v):
            return "'Infinity'::float8" if v > 0 else "'-Infinity'::float8"
        return repr(v) + '::float8'
    return "'" + str(v).replace("'", "''") + "'"


def url_db(url, nom):
    u = urlsplit(url)
    return urlunsplit((u.scheme, u.netloc, '/' + nom, u.query, u.fragment))


def f64(h):
    return None if h is None else __import__('struct').unpack('>d', bytes.fromhex(h))[0]


def pg_ts(t):
    return time.strftime('%Y-%m-%d %H:%M:%S', time.gmtime(int(t))) + f'.{int((t % 1) * 1e6):06d}+00'


# ----------------------------------------------------------------------------- scénarios

def scenario(rnd, now):
    sql = ['SET client_min_messages = warning;', 'TRUNCATE bases, sessions, ssr_sources, ginan_state, alerts CASCADE;',
           'DELETE FROM ssr_config;']
    s = cg.reglages(rnd)
    s['ginan_mountpoint'] = rnd.choice(['GINAN0', 'GINAN0', 'GIN"AN', 'g é', cg.alnum(rnd, 6)])
    if rnd.random() < 0.7:
        s['ginan_password'] = rnd.choice(['pw', 'a"b\\c', 'p\x01w', 'é' * 3])
    if rnd.random() < 0.03:
        sql.append('-- pas de réglages : Err (fetch_one sans ligne)')
    else:
        sql.append(
            'INSERT INTO ssr_config (id, output_password, eph_password, ginan_enabled, ginan_mountpoint, ginan_password,'
            ' ginan_orbit_mountpoint, enabled, output_mountpoint, eph_enabled, eph_mountpoint, provider_id, solution_id)'
            f" VALUES (1, 'x', 'y', {lit(s['ginan_enabled'])}, {lit(s['ginan_mountpoint'])}, {lit(s['ginan_password'])},"
            f" {lit(s['ginan_orbit_mountpoint'])}, {lit(s['enabled'])}, {lit(s['output_mountpoint'])},"
            f" {lit(s['eph_enabled'])}, {lit(s['eph_mountpoint'])}, {lit(s['provider_id'])}, {lit(s['solution_id'])});")
    vus, ids = set(), set()
    propre = rnd.random() < 0.4  # bases en ordre : des stations à coup sûr (alerte de flux muet)
    for _ in range(rnd.choice([0, 1, 2, 3, 4, 6, 8, 12])):
        b = cg.base(rnd)
        mp = b['mountpoint']
        if mp in vus or not mp:
            continue
        vus.add(mp)
        gid = b['ginan_id'] if rnd.random() < 0.4 else None
        if rnd.random() < 0.15:
            # identifiant déjà pris par une autre base : celui que pick_id tirerait
            gid = cg.alnum(rnd, 2).upper() + b['mountpoint'][:2].upper()
        if gid is not None and gid in ids:
            gid = None
        if gid is not None:
            ids.add(gid)
        rcv = {}
        if b['announced_antenna'] is not None:
            rcv['antenna'] = b['announced_antenna']
        if b['antenna_serial'] is not None:
            rcv['antenna_serial'] = b['antenna_serial']
        if b['receiver_type'] is not None:
            rcv['receiver'] = b['receiver_type']
        ant_reel = b['antenna'] if rnd.random() < 0.6 else None
        origin = rnd.choice(['local'] * 8 + ['proxy', 'remote'])
        state = rnd.choice(['active'] * 6 + ['validation', 'degraded', 'quarantine', 'archived'])
        ref_point = rnd.choice([None, 'arp', 'apc_l1', 'marker'])
        if propre:
            ant_reel, origin, state, ref_point = 'TRM59800.00     NONE', 'local', 'active', 'arp'
            for k in ('ref_x', 'ref_y', 'ref_z'):
                if b[k] is None:
                    b[k] = cg.bits(4.2e6)
        sql.append(
            'INSERT INTO bases (mountpoint, origin, identifier, ginan_id, ginan_enabled, state, ref_x, ref_y, ref_z,'
            ' ref_frame, ref_point, receiver, antenna_real, arp_height_m) VALUES ('
            f"{lit(mp)}, {lit(origin)}, {lit(b['identifier'])}, {lit(gid)}, {lit(rnd.random() < 0.8 or propre)}, {lit(state)},"
            f" {lit(f64(b['ref_x']))}, {lit(f64(b['ref_y']))}, {lit(f64(b['ref_z']))}, {lit(b['ref_frame'])},"
            f" {lit(ref_point)}, {lit(json.dumps(rcv)) if rcv or rnd.random() < 0.5 else 'NULL'}::jsonb,"
            f" {lit(ant_reel)}, {lit(f64(b['arp_height_m']))});")
        if rnd.random() < 0.2:
            doc = {'antenna': {'igs_type': rnd.choice(['TRM59800.00', 'LEIAR20', ' ', 'HXCGNSS_A']),
                               'radome': rnd.choice(['SCIS', '', None, 'LEIM'])}}
            sql.append(f'INSERT INTO station_metadata (mountpoint, doc) VALUES ({lit(mp)}, {lit(json.dumps(doc))});')
    k = rnd.random()
    if k < 0.3:
        sql.append("INSERT INTO ssr_sources (name, kind, mountpoint, weight, enabled, host) VALUES ('ginan', 'ssr', "
                   f"{lit(rnd.choice(['GINAN0', 'AUTRE', s['ginan_mountpoint']]))}, {rnd.choice([0, 1, 2])}, "
                   f"{lit(rnd.random() < 0.6)}, {lit(rnd.choice([None, '', ' ', 'ssr.example']))});")
    gm = s['ginan_mountpoint']
    k = rnd.random()
    if k < 0.25:  # flux en cours
        sql.append('INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, received_bytes) VALUES '
                   f"(1, 'source', {lit(gm)}, '{pg_ts(now - rnd.uniform(10, 9000))}', '{pg_ts(now - 5)}', "
                   f'{rnd.randint(0, 10**9)});')
    elif k < 0.5:  # flux terminé, récemment ou il y a longtemps
        t = now - rnd.choice([600, 900, 4000, 90000])
        sql.append('INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at, ended_at, '
                   f"received_bytes) VALUES (1, 'source', {lit(gm)}, '{pg_ts(t - 3600)}', '{pg_ts(t - 1)}', "
                   f"'{pg_ts(t)}', 12);")
    if rnd.random() < 0.1:  # session d'un autre point de montage, ou d'un client
        sql.append('INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at) VALUES '
                   f"(2, {lit(rnd.choice(['source', 'client']))}, {lit(rnd.choice([gm, 'AUTRE']))}, "
                   f"'{pg_ts(now - 100)}', '{pg_ts(now - 1)}');")
    k = rnd.random()
    if k < (0.8 if propre else 0.4):
        w = rnd.choice([None, now - 600, now - 4000, now - 90000])
        sql.append("INSERT INTO ginan_state (id, status, written_at) VALUES (1, 'written', "
                   f"{lit(None) if w is None else repr(pg_ts(w))});")
    if rnd.random() < 0.3:
        sql.append("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES "
                   f"('ginan:silent', {lit(rnd.choice(['info', 'warning']))}, 'ginan', {lit(gm)}, 'ancienne');")
    reglage = {
        'caster': rnd.choice(['caster:2101', '127.0.0.1:2101', 'hôte "x":1']),
        'managed': rnd.random() < 0.05,
        'ref_frame': cg.opt(rnd, cg.REPERES, 0.6),
        'now': cg.bits(rnd.choice([now, now, now - 40 * 86400, 1735689600.0])),
    }
    return '\n'.join(sql) + '\n', reglage


def dossier(rnd, d):
    """Dossier de Ginan : absent (None), neuf (imbriqué), déjà là, ou un fichier à sa place."""
    k = rnd.random()
    if k < 0.1:
        return None
    if k < 0.5:
        return str(d / 'neuf' / 'ginan')
    if k < 0.9:
        (d / 'la').mkdir(exist_ok=True)
        return str(d / 'la') + rnd.choice(['', '/'])
    (d / 'fichier').write_text('x')
    return str(d / 'fichier' / rnd.choice(['', 'sous']))


def etat_db(url):
    requetes = [
        "SELECT 'b', mountpoint, COALESCE(ginan_id, '~') FROM bases ORDER BY mountpoint",
        "SELECT 's', name, kind, mountpoint, weight::text, enabled::text, COALESCE(host, '~'), COALESCE(notes, '~')"
        " FROM ssr_sources ORDER BY name",
        "SELECT 'g', status, COALESCE(detail, '~'), stations::text, skipped::text, COALESCE(stream::text, '~'),"
        " (written_at IS NULL)::text FROM ginan_state ORDER BY id",
        "SELECT 'a', key, level, source, COALESCE(mountpoint, '~'), message, COALESCE(data::text, '~'),"
        " (resolved_at IS NULL)::text FROM alerts ORDER BY id",
    ]
    out = []
    for q in requetes:
        lignes = psql(url, q + ';', rows=True)
        if lignes and lignes[-1] and lignes[-1][-1].endswith('\n'):
            lignes[-1][-1] = lignes[-1][-1][:-1]
        out += [x for x in lignes if x != ['']]
    return out


def etat_dir(d):
    out = []
    if not d.exists():
        return out
    for p in sorted(d.rglob('*')):
        m = stat.S_IMODE(p.lstat().st_mode)
        out.append((str(p.relative_to(d)), oct(m), p.read_bytes() if p.is_file() else None))
    return out


def norm(txt, d):
    return txt.replace(str(d), 'DIR')


def sorte(r):
    if r.startswith('ok '):
        return 'ok'
    return r.split(' ')[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--scenarios', type=int, default=300)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py) ; demande --heure')
    ap.add_argument('--heure', help='tools/heure_figee.c compilé (heure figée des deux programmes, avec --gel)')
    ap.add_argument('--hubctl', help='mh-hubctl (schéma de la base du C au rejeu ; défaut build/mh-hubctl-san)')
    args = ap.parse_args()
    if args.gel and not args.heure:
        ap.error('--gel demande --heure')
    gel = Gel(args.gel) if args.gel else None
    rust_lance = gel is None or gel.enregistrer
    if not rust_lance:
        cg.SORTIE_SSR = SORTIE_DU_RELEVE
    base_url = os.environ['MH_PUB_DB_URL']
    rnd = random.Random(args.graine)
    racine = Path(tempfile.mkdtemp(prefix='ginan-sync-'))
    heure = []
    if gel:
        heure = ['env', 'LD_PRELOAD=' + str(Path(args.heure).resolve()), f'MH_HEURE_FIGEE_MS={int(HEURE_GEL * 1000)}']
    try:
        psql(base_url, 'CREATE DATABASE ginan_rust; CREATE DATABASE ginan_c;')
        ur, uc = url_db(base_url, 'ginan_rust'), url_db(base_url, 'ginan_c')
        # Valeurs propres au passage, hors des clés et des relevés du gel.
        propres = {ur: 'base', str(racine): 'racine'}
        o = cg.Prog(heure + [args.oracle]) if rust_lance else None
        for u in (ur, uc) if rust_lance else ():
            r = o.ask('ginan_migrer ' + cg.hx(u))
            if r != 'ok':
                sys.exit(f'migration : {bytes.fromhex(r.split(" ")[1]).decode() if " " in r else r}')
        if not rust_lance:
            migrer_c(uc, args.hubctl)
        vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
            if args.valgrind else []
        # (programme assaini sous LD_PRELOAD : ASan ne demande plus à venir en premier)
        c = cg.Prog(heure + (['ASAN_OPTIONS=detect_leaks=1:verify_asan_link_order=0'] if heure else []) + vg
                    + [str(Path(args.c).resolve()), 'oracle'])
        atx = cg.fichiers_antex(racine, rnd)
        total = ecarts = 0
        sortes = {}
        compte = dict.fromkeys(['stations', 'écartées', 'écriture refusée', 'flux en cours', 'alertes ouvertes'], 0)
        for n in range(args.scenarios):
            now = HEURE_GEL if gel else time.time()
            sql, reg = scenario(rnd, now)
            if rust_lance:
                psql(ur, sql)
            psql(uc, sql)
            dr, dc = racine / f'r{n}', racine / f'c{n}'
            dr.mkdir()
            dc.mkdir()
            graine_dir = rnd.random()
            ra_dir = dossier(random.Random(graine_dir), dr)
            rc_dir = dossier(random.Random(graine_dir), dc)
            a = None if rnd.random() < 0.2 else rnd.choice(atx)
            for passe in range(2 if rnd.random() < 0.3 else 1):
                jr = dict(reg, url=ur, dir=ra_dir, atx=a)
                jc = dict(reg, url=uc, dir=rc_dir, atx=a)

                def rust():
                    rep = o.ask('ginan_sync ' + cg.hx(json.dumps(jr)))
                    t = norm(bytes.fromhex(rep[3:]).decode() if rep[3:] != '-' else '', dr) \
                        if rep.startswith('ok ') else None
                    return sans_valeurs([rep if t is None else 'ok', t,
                                         [[norm(x, dr) for x in ligne] for ligne in etat_db(ur)], etat_dir(dr)], propres)
                if gel:
                    cle = cle_de('ginan_sync', n, passe, sql, sans_valeurs(jr, {**propres, str(dr): 'dossier'}))
                    rr, tr, er, fr = gel.rust(cle, rust)
                else:
                    rr, tr, er, fr = forme(rust())
                rcc = c.ask('ginan_sync ' + cg.hx(json.dumps(jc)))
                total += 1
                e = []
                if rr == 'ok':
                    rr = 'ok ' + (tr or '')
                if sorte(rr) != sorte(rcc) or rr == 'skip':
                    e.append(f'sorte : Rust {rr[:200]!r} ≠ C {rcc[:200]!r}')
                elif rr.startswith('ok '):
                    tc = norm(bytes.fromhex(rcc[3:]).decode() if rcc[3:] != '-' else '', dc)
                    if tr != tc:
                        e.append(f'rapport :\n  Rust {tr}\n  C    {tc}')
                    rep = json.loads(tr)
                    st = rep['status']
                    sortes[st] = sortes.get(st, 0) + 1
                    compte['stations'] += len(rep['stations'])
                    compte['écartées'] += len(rep['skipped'])
                    compte['écriture refusée'] += 'écriture dans' in (rep['detail'] or '')
                    compte['flux en cours'] += bool(rep['stream'] and rep['stream']['live'])
                else:
                    sortes['err'] = sortes.get('err', 0) + 1
                compte['alertes ouvertes'] += sum(1 for x in er if x[0] == 'a' and x[-1] == 'true'
                                                  and x[5] != 'ancienne')
                ec = sans_valeurs([[norm(x, dc) for x in ligne] for ligne in etat_db(uc)], {uc: 'base', str(racine): 'racine'})
                if er != ec:
                    e.append(f'tables :\n  Rust {er}\n  C    {ec}')
                # « eteint » n'existe pas chez le Rust : essai_ginan_eteint.py le contrôle.
                fc = [x for x in etat_dir(dc) if x[0] != 'eteint']
                if not rust_lance:
                    fc = [(f, droits, ginan_du_releve(f, v)) for f, droits, v in fc]
                fc = forme(sans_valeurs(fc, {uc: 'base', str(racine): 'racine'}))
                if fr != fc:
                    e.append(f'dossier :\n  Rust {fr}\n  C    {fc}')
                if e:
                    ecarts += 1
                    print(f'ÉCART scénario {n} passe {passe} : ' + '\n'.join(e))
        print(f'ginan_sync : {total - ecarts}/{total} générations identiques '
              f'({", ".join(f"{k} {v}" for k, v in sorted(sortes.items()))})')
        print('dont : ' + ', '.join(f'{k} {v}' for k, v in compte.items()))
        if o:
            o.close()
        if c.close() != 0:
            ecarts += 1
            print('ÉCART : le programme C ne s\'est pas arrêté proprement (valgrind ou ASan)')
        defauts = gel.fin() if gel else []
        for x in defauts:
            print('DÉFAUT ' + x)
        print(f'TOTAL : {total} générations, {ecarts} écarts')
        sys.exit(1 if ecarts or defauts else 0)
    finally:
        shutil.rmtree(racine, ignore_errors=True)


if __name__ == '__main__':
    main()
