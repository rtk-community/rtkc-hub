#!/usr/bin/env python3
"""Banc « nuit » : que voient les Stations pendant la sauvegarde quotidienne du hub ?

Protocole et critères : docs/exploitation/coupure-nuit-0230.md (écrit avant la première mesure).
Tout reste sur 127.0.0.1 : un PostgreSQL local réglé comme docker-compose.yml, une base remplie
comme un hub de 10 bases après 30 jours, le vrai back-office, trois liaisons de Station simulées
au rythme et avec les délais du vrai client (crates/station-core/src/hub.rs), et le script de
sauvegarde du dépôt lancé tel quel (seul le dossier /backups est remplacé par celui du banc).

    banc_nuit.py preparer --hub BIN [--volume-go 40]   PostgreSQL, migrations, bases, jetons
    banc_nuit.py remplir                               2,6 millions de fenêtres QC, ciel, télémétrie
    banc_nuit.py pg [--limites]                        (re)lance PostgreSQL ; --limites : 2 processeurs
                                                       et 1 Go de mémoire, comme docker-compose.yml
    banc_nuit.py brider --ecriture 20 --lecture 40     bride le volume (Mo/s) ; « debrider » l'enlève
    banc_nuit.py passe --hub BIN --script deploy/backup.sh --sortie F.json [--purge]
    banc_nuit.py sauvegarde --script deploy/backup.sh  sauvegarde seule (base au repos), restaurée
                                                       dans une base vide, lignes comptées
    banc_nuit.py resume F.json…                        tableau par phase
    banc_nuit.py arreter                               arrête tout et supprime le dossier du banc

Le volume bridé et les limites demandent d'être root sur une machine à groupes de contrôle v1
(blkio, memory, cpu) : c'est le cas du conteneur d'essai. Sans eux, le banc tourne en condition A
(disque rapide) seulement.

Variables : BANC_DIR (défaut /var/tmp/hub-nuit), PG_BIN (défaut : la version la plus récente
installée dans /usr/lib/postgresql).
"""
import argparse
import http.client
import json
import os
import random
import re
import secrets
import shutil
import signal
import subprocess
import sys
import threading
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[2]
os.environ.setdefault('BANC_DIR', '/var/tmp/hub-nuit')
if 'PG_BIN' not in os.environ:
    versions = sorted((p for p in Path('/usr/lib/postgresql').glob('*/bin') if (p / 'initdb').exists()),
                      key=lambda p: int(p.parent.name) if p.parent.name.isdigit() else 0)
    if versions:
        os.environ['PG_BIN'] = str(versions[-1])
# Un banc déjà préparé garde la version de PostgreSQL avec laquelle sa base a été créée.
_etat = Path(os.environ['BANC_DIR']) / 'etat.json'
if _etat.exists():
    _pg = json.loads(_etat.read_text()).get('pg_bin')
    if _pg:
        os.environ['PG_BIN'] = _pg
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

D = banc.BANC_DIR
VOL = D / 'vol'
PGDATA = VOL / 'pg'
BACKUPS = VOL / 'backups'
BASE = 'hub'
MONTAGES = [f'NUIT{i:02d}' for i in range(1, 11)]
LIAISONS = MONTAGES[:3]          # le site du propriétaire a trois récepteurs
CG = 'hub-nuit-pg'
# Réglages de docker-compose.yml (service db), plus ce qu'il faut pour voir ce qui attend.
PG_OPTIONS = ("-c shared_buffers=256MB -c effective_cache_size=1GB -c work_mem=4MB "
              "-c max_connections=60 -c wal_compression=on -c checkpoint_timeout=15min "
              "-c log_lock_waits=on -c log_checkpoints=on -c log_min_duration_statement=2000 "
              "-c log_line_prefix='%m [%p] %a '")


def dire(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def etat():
    return banc.etat()


def sauver_etat(st):
    f = D / 'etat.json'
    f.write_text(json.dumps(st))
    os.chmod(f, 0o600)


def psql(st, sql, db=BASE, role='postgres', delai=3600):
    mdp = st['pg_super_password'] if role == 'postgres' else st['hub_db_password']
    r = subprocess.run([str(banc.PG_BIN / 'psql'), '-X', '-h', '127.0.0.1', '-p', str(st['pg_port']),
                        '-U', role, '-d', db, '-v', 'ON_ERROR_STOP=1', '-Atq'],
                       input=sql.encode(), env=dict(os.environ, PGPASSWORD=mdp),
                       capture_output=True, timeout=delai)
    if r.returncode != 0:
        raise RuntimeError(f'psql : {r.stderr.decode(errors="replace").strip()[:800]}')
    return r.stdout.decode()


# ----------------------------------------------------------------------------- machine

def cg(ctrl):
    return Path('/sys/fs/cgroup') / ctrl / CG


def pg_arreter():
    if (PGDATA / 'postmaster.pid').exists():
        subprocess.run(banc.pg_cmd([str(banc.PG_BIN / 'pg_ctl'), '-D', str(PGDATA), '-m', 'fast', 'stop']),
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)


def pg_demarrer(st, limites):
    """Lance PostgreSQL ; `limites` : dans un groupe de contrôle à 2 processeurs et 1 Go (cache
    de fichiers compris, comme le `mem_limit` de Docker)."""
    pg_arreter()
    cmd = banc.pg_cmd([str(banc.PG_BIN / 'pg_ctl'), '-D', str(PGDATA), '-l', str(D / 'postgres.log'),
                       '-o', f"-h 127.0.0.1 -p {st['pg_port']} -k {PGDATA} {PG_OPTIONS}", '-w', 'start'])
    if limites:
        if not banc.en_root() or not Path('/sys/fs/cgroup/memory').is_dir():
            sys.exit('--limites : root et groupes de contrôle v1 (memory, cpu) nécessaires')
        for ctrl in ('memory', 'cpu'):
            cg(ctrl).mkdir(exist_ok=True)
        (cg('memory') / 'memory.limit_in_bytes').write_text(str(1 << 30))
        (cg('cpu') / 'cpu.cfs_period_us').write_text('100000')
        (cg('cpu') / 'cpu.cfs_quota_us').write_text('200000')
        # Le cache de fichiers déjà en mémoire n'est compté à personne : on le vide, sinon la
        # base limitée profiterait de toute la mémoire de la machine d'essai.
        subprocess.run(['sync'], check=False)
        Path('/proc/sys/vm/drop_caches').write_text('3')
        entrer = ' && '.join(f'echo $$ > {cg(c)}/cgroup.procs' for c in ('memory', 'cpu'))
        cmd = ['sh', '-c', entrer + ' && exec "$@"', 'sh'] + cmd
    (D / 'postgres.log').touch()
    if banc.en_root():
        shutil.chown(D / 'postgres.log', banc.PG_USER, banc.PG_USER)
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, timeout=120)
    st['limites'] = bool(limites)
    sauver_etat(st)


def bride(st, ecriture, lecture):
    dev = st.get('loop_dev')
    if not dev:
        sys.exit('pas de volume à part : « preparer --volume-go N » d\'abord')
    for nom, v in (('write', ecriture), ('read', lecture)):
        Path(f'/sys/fs/cgroup/blkio/blkio.throttle.{nom}_bps_device').write_text(
            f'{dev} {int(v * 1024 * 1024)}')
    st['bride'] = {'ecriture_mo_s': ecriture, 'lecture_mo_s': lecture} if ecriture or lecture else None
    sauver_etat(st)


# ----------------------------------------------------------------------------- préparation

def appel(port, methode, chemin, corps=None, jeton=None, delai=30, entetes=None):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=delai)
    try:
        h = {'Accept': 'application/json'}
        if jeton:
            h['Authorization'] = f'Bearer {jeton}'
        if entetes:
            h.update(entetes)
        data = None
        if corps is not None:
            data = json.dumps(corps).encode()
            h['Content-Type'] = 'application/json'
        c.request(methode, chemin, body=data, headers=h)
        r = c.getresponse()
        b = r.read()
        try:
            v = json.loads(b) if b else None
        except ValueError:
            v = None
        return r.status, v
    finally:
        c.close()


def lancer_hub(st, binaire, nom='hub'):
    racine = D / 'hub'
    racine.mkdir(exist_ok=True)
    port = banc.port_libre()
    env = banc.env_hub(st, BASE, port, racine)
    h = banc.Hub(nom, Path(binaire).resolve(), env, port, racine)
    h.attendre(180)
    return h


def preparer(a):
    if (D / 'etat.json').exists():
        sys.exit(f'banc déjà préparé dans {D} (« banc_nuit.py arreter » pour repartir de zéro)')
    D.mkdir(parents=True, exist_ok=True)
    os.chmod(D, 0o711)
    VOL.mkdir(exist_ok=True)
    st = {
        'pg_port': banc.port_libre(), 'port_ferme': banc.reserver_port_ferme(),
        'pg_super_password': secrets.token_urlsafe(24), 'hub_db_password': secrets.token_hex(16),
        'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
        'mapi_password': secrets.token_urlsafe(18), 'pg_bin': str(banc.PG_BIN),
    }
    if a.volume_go:
        if not banc.en_root():
            sys.exit('--volume-go : root nécessaire (périphérique boucle)')
        img = D / 'vol.img'
        subprocess.run(['truncate', '-s', f'{a.volume_go}G', str(img)], check=True)
        loop = subprocess.run(['losetup', '--find', '--show', str(img)], check=True,
                              capture_output=True).stdout.decode().strip()
        subprocess.run(['mkfs.ext4', '-q', loop], check=True)
        subprocess.run(['mount', loop, str(VOL)], check=True)
        s = os.stat(loop)
        st['loop'] = loop
        st['loop_dev'] = f'{os.major(s.st_rdev)}:{os.minor(s.st_rdev)}'
    os.chmod(VOL, 0o711)
    PGDATA.mkdir(exist_ok=True)
    BACKUPS.mkdir(exist_ok=True)
    pw = D / 'pw'
    pw.write_text(st['pg_super_password'])
    os.chmod(pw, 0o600)
    if banc.en_root():
        shutil.chown(PGDATA, banc.PG_USER, banc.PG_USER)
        shutil.chown(pw, banc.PG_USER, banc.PG_USER)
    subprocess.run(banc.pg_cmd([str(banc.PG_BIN / 'initdb'), '-D', str(PGDATA), '-U', 'postgres',
                                '--pwfile', str(pw), '--auth=scram-sha-256', '--no-locale', '-E', 'UTF8']),
                   check=True, stdout=subprocess.DEVNULL, timeout=300)
    pw.unlink()
    sauver_etat(st)
    pg_demarrer(st, False)
    psql(st, f"CREATE ROLE hub LOGIN PASSWORD '{st['hub_db_password']}' CREATEDB", db='postgres')
    psql(st, f'CREATE DATABASE {BASE} OWNER hub', db='postgres')
    h = lancer_hub(st, a.hub, 'preparation')
    try:
        time.sleep(1)
        psql(st, "INSERT INTO bases (mountpoint, origin, state, identifier, country, network, lat, lon,"
                 " qc_enabled, ref_x, ref_y, ref_z, ref_source) VALUES " + ', '.join(
                     f"('{m}', 'local', 'active', '{m.title()}', 'FRA', '', {45 + i / 10}, {4 + i / 10}, true,"
                     f" 4433469.9, 362672.7, 4556211.6, 'ppp')" for i, m in enumerate(MONTAGES)))
        code, v = appel(h.port, 'POST', '/api/v1/auth/login',
                        {'username': 'admin', 'password': st['admin_password']})
        if code != 200:
            sys.exit(f'connexion admin : {code} {v}')
        st['jetons'] = {}
        for m in LIAISONS:
            code, r = appel(h.port, 'POST', f'/api/v1/bases/{m}/station-tokens',
                            {'scopes': ['status:read', 'telemetry:write']}, jeton=v['token'])
            if code != 200:
                sys.exit(f'jeton de {m} : {code} {r}')
            st['jetons'][m] = r['token']
        sauver_etat(st)
    finally:
        h.arreter()
    n = psql(st, 'SELECT count(*) FROM _sqlx_migrations').strip()
    dire(f'banc prêt dans {D} : PostgreSQL {banc.PG_BIN.parent.name}, {n} migrations, '
         f'{len(MONTAGES)} bases, {len(LIAISONS)} jetons' + (f', volume {st["loop"]}' if a.volume_go else ''))


SQL_QC = """
INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg,
       latency_ms_max, msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y, pos_z,
       pos_dev_m, score, seq, health_detail, station_snapshot, last_by_type)
SELECT m, t, 10, 4200 + (random() * 900)::int, 52, 0, 10, round((150 + random() * 120)::numeric, 3),
       round((260 + random() * 400)::numeric, 3),
       jsonb_build_object('1005', 1, '1033', 1, '1077', 10, '1087', 10, '1097', 10, '1127', 10, '1230', 1,
                          '1019', (random() * 3)::int, '1045', (random() * 3)::int, '1042', (random() * 3)::int,
                          '1020', (random() * 3)::int),
       jsonb_build_object('G', 8 + (random() * 4)::int, 'R', 6 + (random() * 3)::int,
                          'E', 7 + (random() * 4)::int, 'C', 10 + (random() * 6)::int),
       jsonb_build_object('G', '["L1","L2","L5"]'::jsonb, 'R', '["G1","G2"]'::jsonb,
                          'E', '["E1","E5a","E5b"]'::jsonb, 'C', '["B1","B2","B3"]'::jsonb),
       true, true, true, true, round((4433469.9 + random() / 100)::numeric, 4),
       round((362672.7 + random() / 100)::numeric, 4), round((4556211.6 + random() / 100)::numeric, 4),
       round((random() / 100)::numeric, 4), 90 + (random() * 10)::int, g,
       jsonb_build_object('continuite', 100, 'latence', 90 + (random() * 10)::int, 'messages', 100,
                          'position', round((95 + random() * 5)::numeric, 2),
                          'satellites', round((88 + random() * 12)::numeric, 2), 'bandes', 100, 'notes',
                          jsonb_build_array('flux complet', 'quatre constellations', 'position stable')),
       jsonb_build_object('state', 'active', 'ref_source', 'ppp', 'has_ref', true, 'source_generation', 1,
                          'reference_generation', 1, 'last_frame_at', t, 'source_since', :'debut'::timestamptz),
       jsonb_build_object('1005', t - random() * interval '9 seconds', '1033', t - random() * interval '9 seconds',
                          '1077', t - random() * interval '1 second', '1087', t - random() * interval '1 second',
                          '1097', t - random() * interval '1 second', '1127', t - random() * interval '1 second',
                          '1230', t - random() * interval '9 seconds', '1019', t - random() * interval '9 seconds',
                          '1045', t - random() * interval '9 seconds', '1042', t - random() * interval '9 seconds',
                          '1020', t - random() * interval '9 seconds')
  FROM (SELECT g, :'debut'::timestamptz + g * interval '10 seconds' AS t
          FROM generate_series(:de::bigint, :a::bigint) g) s
 CROSS JOIN unnest(:'montages'::text[]) m
 ORDER BY g, m;
"""

SQL_CIEL = """
INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite)
SELECT m, t, 60,
       (SELECT jsonb_agg(jsonb_build_object('sat', chr(71 - (i % 4) * 2) || lpad((i / 4 + 1)::text, 2, '0'),
                'az', round((random() * 360)::numeric, 1), 'el', round((random() * 90)::numeric, 1),
                'lli', (random() * 1.02)::int,
                'cn0', jsonb_build_object('1C', round((30 + random() * 20)::numeric, 1),
                                          '2W', round((28 + random() * 18)::numeric, 1),
                                          '5Q', round((33 + random() * 15)::numeric, 1))))
          FROM generate_series(0, 35) i),
       jsonb_build_object('types', jsonb_build_object('1005', 6, '1033', 6, '1077', 60, '1087', 60,
                          '1097', 60, '1127', 60, '1230', 6), 'station_ids', '[0]'::jsonb, 'cadence_s', 1,
                          'jitter_s', round((random() / 10)::numeric, 4), 'epoch_grid_s', 1,
                          'phases', 2000 + (random() * 200)::int,
                          'half_cycles', 0, 'signals', '["G1C","G2W","G5Q","R1C","R2C","E1C","E5Q","E7Q","C2I","C6I","C7I"]'::jsonb,
                          'sigqc', jsonb_build_object('epochs', 60, 'slips', (random() * 4)::int,
                                    'completeness', round((0.95 + random() / 20)::numeric, 4),
                                    'mp_rms_m', jsonb_build_object('G1C', round((0.2 + random() / 2)::numeric, 3),
                                         'E1C', round((0.2 + random() / 2)::numeric, 3),
                                         'R1C', round((0.3 + random() / 2)::numeric, 3),
                                         'C2I', round((0.2 + random() / 2)::numeric, 3))))
  FROM (SELECT g, :'debut'::timestamptz + g * interval '60 seconds' AS t
          FROM generate_series(:de::bigint, :a::bigint) g) s
 CROSS JOIN unnest(:'montages'::text[]) m
 ORDER BY g, m;
"""

SQL_TELEMETRIE = """
INSERT INTO telemetry (mountpoint, at, data)
SELECT m, t, jsonb_build_object('api_version', '1.0', 'mountpoint', m, 'sample_id', gen_random_uuid(),
       'observed_at_utc', t, 'time_scale', 'UTC',
       'host', jsonb_build_object('cpu_pct', round((8 + random() * 30)::numeric, 1),
               'temp_c', round((44 + random() * 12)::numeric, 1), 'mem_used_pct', round((30 + random() * 9)::numeric, 1),
               'disk_used_pct', 41, 'uptime_s', g * 60, 'load_1', round((random())::numeric, 2), 'throttled', false,
               'software', 'rtkc-station', 'version', '0.9.0', 'kernel', '6.6.51-rpi', 'model', 'Raspberry Pi 4'),
       'network', jsonb_build_object('interface', 'eth0', 'link', 'up', 'rx_bps', 900 + (random() * 400)::int,
               'tx_bps', 5200 + (random() * 1800)::int, 'vpn', true, 'latency_ms', round((3 + random() * 9)::numeric, 2)),
       'receiver', jsonb_build_object('model', 'mosaic-X5', 'firmware', '4.14.10', 'frames', 60 + g % 4,
               'crc_errors', 0, 'sats', 36, 'age_s', 0.2, 'input', 'serial', 'baud', 115200),
       'services', jsonb_build_object('pipeline', 'ok', 'outputs', jsonb_build_array(
               jsonb_build_object('name', 'hub', 'state', 'connected', 'frames', 3600 + g % 60),
               jsonb_build_object('name', 'centipede', 'state', 'connected', 'frames', 3600 + g % 60),
               jsonb_build_object('name', 'rinex', 'state', 'recording', 'files', 24))))
  FROM (SELECT g, :'debut'::timestamptz + g * interval '60 seconds' AS t
          FROM generate_series(:de::bigint, :a::bigint) g) s
 CROSS JOIN unnest(:'montages'::text[]) m
 ORDER BY g, m;
"""


def psql_vars(st, sql, variables, delai=7200):
    args = [str(banc.PG_BIN / 'psql'), '-X', '-h', '127.0.0.1', '-p', str(st['pg_port']), '-U', 'postgres',
            '-d', BASE, '-v', 'ON_ERROR_STOP=1', '-Atq']
    for k, v in variables.items():
        args += ['-v', f'{k}={v}']
    r = subprocess.run(args, input=sql.encode(), env=dict(os.environ, PGPASSWORD=st['pg_super_password']),
                       capture_output=True, timeout=delai)
    if r.returncode != 0:
        raise RuntimeError(f'psql : {r.stderr.decode(errors="replace").strip()[:800]}')
    return r.stdout.decode()


def inserer_jours(st, debut, de_jour, a_jour):
    """Fenêtres QC (une par base toutes les 10 s), ciel et télémétrie (une par base et par
    minute), du jour `de_jour` au jour `a_jour` exclu, comptés depuis `debut`."""
    mt = '{' + ','.join(MONTAGES) + '}'
    for j in range(de_jour, a_jour):
        v = {'debut': debut, 'montages': mt}
        psql_vars(st, SQL_QC, dict(v, de=j * 8640 + 1, a=(j + 1) * 8640))
        psql_vars(st, SQL_CIEL, dict(v, de=j * 1440 + 1, a=(j + 1) * 1440))
        psql_vars(st, SQL_TELEMETRIE, dict(v, de=j * 1440 + 1, a=(j + 1) * 1440))
        dire(f'  jour {j + 1}/{a_jour} rempli')


def remplir(a):
    st = etat()
    if int(psql(st, 'SELECT count(*) FROM stream_qc').strip()) > 1000:
        sys.exit('base déjà remplie')
    jours = a.jours
    debut = psql(st, f"SELECT (date_trunc('second', now()) - interval '{jours} days')::text").strip()
    st['debut'] = debut
    st['jours'] = jours
    sauver_etat(st)
    psql(st, 'ALTER TABLE stream_qc DISABLE TRIGGER station_qc')
    try:
        inserer_jours(st, debut, 0, jours)
    finally:
        psql(st, 'ALTER TABLE stream_qc ENABLE TRIGGER station_qc')
    mt = ', '.join(f"'{m}'" for m in MONTAGES)
    psql(st, f"""
INSERT INTO station_state (mountpoint, source_generation, reference_generation, qc_seq, last_qc_at)
SELECT m, 1, 1, {jours * 8640}, now() FROM unnest(ARRAY[{mt}]) m
    ON CONFLICT (mountpoint) DO UPDATE SET source_generation = 1, reference_generation = 1,
       qc_seq = EXCLUDED.qc_seq, last_qc_at = EXCLUDED.last_qc_at;
INSERT INTO station_generations (mountpoint, kind, generation, started_at, reason)
SELECT m, k, 1, '{debut}'::timestamptz, 'first_seen' FROM unnest(ARRAY[{mt}]) m, unnest(ARRAY['source','reference']) k
    ON CONFLICT DO NOTHING;
UPDATE bases SET last_seen_at = now(), last_qc_at = now() WHERE mountpoint IN ({mt});
""")
    dire('  VACUUM ANALYZE…')
    psql(st, 'VACUUM (ANALYZE)')
    psql(st, 'CHECKPOINT')
    dire(tailles(st))


def tailles(st):
    t = psql(st, """SELECT relname || ' : ' || n_live_tup || ' lignes, ' || pg_size_pretty(pg_total_relation_size(relid))
                      FROM pg_stat_user_tables WHERE relname IN ('stream_qc','stream_sky','telemetry','station_state')
                     ORDER BY pg_total_relation_size(relid) DESC""").strip().replace('\n', ' ; ')
    b = psql(st, "SELECT pg_size_pretty(pg_database_size(current_database()))").strip()
    return f'base de {b} ({t})'


# ----------------------------------------------------------------------------- Stations simulées

# Cadences et délais de crates/station-core/src/hub.rs (CADENCES, MIN_GAP, Client::get, events_loop).
CADENCES = [('status', '/api/v1/station/status', 10), ('generations', '/api/v1/station/generations', 60),
            ('position_check', '/api/v1/station/position-check', 300),
            ('stream_advice', '/api/v1/station/stream-advice', 600),
            ('metadata', '/api/v1/station/metadata', 600), ('update', '/api/v1/station/update', 600),
            ('fleet_context', '/api/v1/station/fleet-context', 120)]
PAS_S = 2.1
DELAI_LECTURE, DELAI_ECRITURE, DELAI_EVENEMENTS = 15, 20, 45


def maintenant_utc():
    return datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%S.%f')[:-3] + 'Z'


class Liaison:
    """Une liaison Station → hub : la boucle des lectures et de la télémétrie, et la lecture
    longue des événements, comme `hub::run` et `events_loop`."""

    def __init__(self, port, montage, jeton, mesures, verrou, stop):
        self.port, self.mp, self.jeton = port, montage, jeton
        self.mesures, self.verrou, self.stop = mesures, verrou, stop
        self.generation = None
        self.fils = [threading.Thread(target=self.boucle, daemon=True),
                     threading.Thread(target=self.evenements, daemon=True)]

    def lancer(self):
        for f in self.fils:
            f.start()

    def requete(self, conn, nom, methode, chemin, delai, corps=None, entetes=None):
        """Rend (connexion, code ou None, json, attente demandée par le hub)."""
        t0 = time.time()
        code, v, err, apres = None, None, None, None
        try:
            if conn is None:
                conn = http.client.HTTPConnection('127.0.0.1', self.port, timeout=delai)
            conn.timeout = delai
            if conn.sock is not None:
                conn.sock.settimeout(delai)
            h = {'Accept': 'application/json', 'Authorization': f'Bearer {self.jeton}'}
            data = None
            if corps is not None:
                data = json.dumps(corps).encode()
                h['Content-Type'] = 'application/json'
            if entetes:
                h.update(entetes)
            conn.request(methode, chemin, body=data, headers=h)
            r = conn.getresponse()
            b = r.read()
            code = r.status
            try:
                v = json.loads(b) if b else None
            except ValueError:
                v = None
            if isinstance(v, dict):
                apres = v.get('retry_after_s')
        except Exception as e:  # délai dépassé, connexion fermée : erreur de transport
            err = f'{type(e).__name__}: {e}'[:120]
            try:
                conn.close()
            except Exception:
                pass
            conn = None
        d = time.time() - t0
        coupure = code is None or code >= 500
        with self.verrou:
            self.mesures.append({'t': round(t0, 3), 'mp': self.mp, 'nom': nom, 'duree_s': round(d, 3),
                                 'code': code, 'erreur': err, 'coupure': coupure})
        return conn, code, v, apres

    @staticmethod
    def recul(essais, apres):
        # retry_delay : 2 × 2^n secondes (300 au plus), aléa de 0,5 à 1, jamais moins de 2 s ni
        # moins que l'attente demandée par le hub.
        e = min(2.0 * 2 ** min(essais, 16), 300.0) * random.uniform(0.5, 1.0)
        return max(e, float(apres or 0), 2.0)

    def boucle(self):
        conn, essais, prochain_essai = None, 0, 0.0
        du = {}
        telemetrie = time.time() + 15
        meta = False
        while not self.stop.is_set():
            time.sleep(PAS_S)
            now = time.time()
            if now < prochain_essai:
                continue
            if not meta:
                travail = ('meta', 'GET', '/api/v1/meta', DELAI_LECTURE, None, None)
            else:
                dus = [(du.get(n, 0), n, p) for n, p, _ in CADENCES if du.get(n, 0) <= now]
                if dus:
                    _, n, p = min(dus)
                    travail = (n, 'GET', p, DELAI_LECTURE, None, None)
                elif now >= telemetrie and self.generation is not None:
                    telemetrie = now + 60
                    cle = str(uuid.uuid4())
                    corps = {'api_version': '1.0', 'mountpoint': self.mp, 'sample_id': cle,
                             'observed_at_utc': maintenant_utc(), 'time_scale': 'UTC',
                             'host': {'cpu_pct': 12.5, 'temp_c': 48.2, 'mem_used_pct': 31.0, 'uptime_s': 86400},
                             'network': {'interface': 'eth0', 'link': 'up'},
                             'receiver': {'model': 'mosaic-X5', 'frames': 60, 'crc_errors': 0},
                             'services': {'pipeline': 'ok'}}
                    travail = ('telemetry', 'POST', '/api/v1/station/telemetry', DELAI_ECRITURE, corps,
                               {'Idempotency-Key': cle, 'If-Match': f'"{self.generation}"'})
                else:
                    continue
            nom, methode, chemin, delai, corps, entetes = travail
            conn, code, v, apres = self.requete(conn, nom, methode, chemin, delai, corps, entetes)
            cadence = next((c for n, _, c in CADENCES if n == nom), 3600)
            if code is not None and code < 500 and code != 429:
                essais, prochain_essai = 0, 0.0
                # Une réponse 4xx (ressource absente pour cette base) : pas rejouée avant son heure.
                du[nom] = now + (cadence if code < 400 else 600)
                meta = meta or nom == 'meta'
                if nom == 'status' and isinstance(v, dict):
                    self.generation = (v.get('source') or {}).get('source_generation', self.generation)
            else:
                d = self.recul(essais, apres)
                essais += 1
                prochain_essai = now + d
                du[nom] = prochain_essai

    def evenements(self):
        conn, essais, apres_seq = None, 0, 0
        while not self.stop.is_set():
            conn, code, v, apres = self.requete(
                conn, 'events', 'GET', f'/api/v1/station/events?after={apres_seq}&wait_s=30', DELAI_EVENEMENTS)
            if code == 200 and isinstance(v, dict):
                essais = 0
                apres_seq = v.get('next_after', apres_seq)
            elif code in (409, 410) and isinstance(v, dict) and 'oldest_available_seq' in v:
                apres_seq = max(0, v['oldest_available_seq'] - 1)
            else:
                self.stop.wait(self.recul(essais, apres))
                essais += 1


SQL_FENETRE = ("INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg,"
               " latency_ms_max, msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y,"
               " pos_z, pos_dev_m, score) VALUES ('{m}', 10, 4500, 52, 0, 10, 190, 270,"
               " '{{\"1005\":1,\"1033\":1,\"1077\":10,\"1087\":10,\"1097\":10,\"1127\":10,\"1230\":1}}',"
               " '{{\"G\":10,\"R\":8,\"E\":9,\"C\":13}}', '{{\"G\":[\"L1\",\"L2\",\"L5\"]}}', true, true, true, true,"
               " 4433469.9, 362672.7, 4556211.6, 0.005, 98);")


def injecteur(st, stop, releve):
    """Comme gnss-qc : une fenêtre par base toutes les 10 s (chaque insertion validée à part)."""
    sql = '\n'.join(SQL_FENETRE.format(m=m) for m in MONTAGES)
    while not stop.is_set():
        t0 = time.time()
        try:
            psql(st, sql, role='hub', delai=120)
            ok = True
        except Exception:
            ok = False
        releve.append({'t': round(t0, 3), 'duree_s': round(time.time() - t0, 3), 'ok': ok})
        stop.wait(max(0.0, 10 - (time.time() - t0)))


SQL_ATTENTES = """SELECT extract(epoch FROM clock_timestamp())::bigint,
       CASE WHEN application_name = '' THEN 'hub' ELSE application_name END, state,
       coalesce(wait_event_type, 'actif'), coalesce(wait_event, 'actif'),
       round(extract(epoch FROM clock_timestamp() - query_start)::numeric, 1),
       replace(left(query, 60), E'\\n', ' ')
  FROM pg_stat_activity
 WHERE datname = 'hub' AND pid <> pg_backend_pid() AND state <> 'idle' \\watch 1
"""


def lancer_releve(st, fichier):
    """Chaque seconde : ce que fait ou attend chaque connexion occupée."""
    f = open(fichier, 'wb')
    p = subprocess.Popen([str(banc.PG_BIN / 'psql'), '-X', '-h', '127.0.0.1', '-p', str(st['pg_port']),
                          '-U', 'postgres', '-d', BASE, '-At', '-F', '\t'],
                         stdin=subprocess.PIPE, stdout=f, stderr=subprocess.DEVNULL,
                         env=dict(os.environ, PGPASSWORD=st['pg_super_password']))
    p.stdin.write(SQL_ATTENTES.encode())
    p.stdin.flush()
    return p, f


def lire_releve(fichier, de, a):
    """Par programme : combien de secondes-connexions passées dans chaque attente, entre deux dates."""
    compte, longues = {}, 0
    for ligne in Path(fichier).read_text(errors='replace').splitlines():
        c = ligne.split('\t')
        if len(c) < 7 or not c[0].isdigit() or not de <= int(c[0]) <= a:
            continue
        cle = f'{c[1]} : {c[3]}/{c[4]}' if c[3] != 'actif' else f'{c[1]} : au travail'
        compte[cle] = compte.get(cle, 0) + 1
        try:
            longues += c[1] == 'hub' and float(c[5]) >= 5
        except ValueError:
            pass
    return dict(sorted(compte.items(), key=lambda kv: -kv[1])), longues


# ----------------------------------------------------------------------------- sauvegarde

def script_du_banc(script):
    """Le script du dépôt, tel quel : seul le dossier /backups devient celui du banc."""
    texte = Path(script).read_text()
    copie = D / 'hub-backup.sh'
    copie.write_text(texte.replace('/backups', str(BACKUPS)))
    return copie


def lancer_sauvegarde(st, script, heure, *, detail=False):
    """Lance le script comme le fait le conteneur « backup » : il attend BACKUP_AT puis copie."""
    env = {'PATH': f'{banc.PG_BIN}:/usr/bin:/bin', 'HOME': str(D), 'LANG': 'C.UTF-8', 'TZ': 'Europe/Paris',
           'BACKUP_AT': heure, 'PGPASSWORD': st['hub_db_password'],
           'HUB_BACKUP_DETAIL': '1' if detail else '0',
           # Le script appelle « pg_dump -h db » : même commande, adresse et port du banc.
           'PGHOSTADDR': '127.0.0.1', 'PGPORT': str(st['pg_port'])}
    journal = open(D / 'sauvegarde.log', 'wb')
    p = subprocess.Popen(['/bin/sh', str(script_du_banc(script))], env=env, stdout=journal,
                         stderr=subprocess.STDOUT, start_new_session=True)
    return p, journal


def attendre_sauvegarde(p, delai):
    """Rend (réussie ?, date de fin) dès que le script annonce la fin de la copie."""
    fin = time.time() + delai
    while time.time() < fin:
        t = (D / 'sauvegarde.log').read_text(errors='replace')
        if 'sauvegarde OK' in t:
            return True, time.time()
        if 'ALERTE' in t or p.poll() is not None:
            return False, time.time()
        time.sleep(0.5)
    return False, time.time()


def tuer(p):
    if p.poll() is None:
        try:
            os.killpg(p.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, signal.SIGKILL)


def prochaine_minute(dans_s):
    """Date (epoch) et « HH:MM » (heure de Paris, comme le conteneur) de la première minute
    ronde au moins `dans_s` secondes plus tard."""
    t = (int(time.time() + dans_s) // 60 + 1) * 60
    os.environ['TZ'] = 'Europe/Paris'
    time.tzset()
    return t, time.strftime('%H:%M', time.localtime(t))


def derniere_copie():
    f = sorted(BACKUPS.glob('hub-*.sql.gz'), key=lambda p: p.stat().st_mtime)
    return f[-1] if f else None


def copie_complete(f):
    if subprocess.run(['gzip', '-t', str(f)]).returncode != 0:
        return False
    fin = subprocess.run(f'gunzip -c {f} | tail -n 5', shell=True, capture_output=True).stdout
    return b'PostgreSQL database dump complete' in fin


# Ordres de crates/hub/src/db.rs (purge), rétention de 30 jours.
SQL_PURGE = '\n'.join(
    [f"DELETE FROM {t} WHERE {c} < now() - make_interval(days => 30);" for t, c in [
        ('stream_qc', 'at'), ('error_reports', 'last_at'), ('traffic', 'minute'), ('telemetry', 'at'),
        ('base_ppp', 'at'), ('base_rtk', 'at'), ('base_hybrid', 'at'), ('base_network_history', 'at'),
        ('stream_sky', 'at'), ('host_metrics', 'at'), ('station_events', 'at'),
        ('service_probe_results', 'at')]])


# ----------------------------------------------------------------------------- passe

def centile(v, p):
    if not v:
        return None
    v = sorted(v)
    return v[min(len(v) - 1, int(round(p / 100 * (len(v) - 1))))]


def stats(mesures, de, a, arret=None):
    """Requêtes parties pendant la phase. Celles encore en cours quand le banc arrête le hub (la
    lecture longue des événements, coupée par cet arrêt) ne sont pas des mesures : écartées."""
    m = [x for x in mesures if de <= x['t'] < a and (arret is None or x['t'] + x['duree_s'] < arret)]
    d = [x['duree_s'] for x in m if x['nom'] != 'events']    # la lecture longue attend exprès 30 s
    ev = [x for x in m if x['nom'] == 'events']
    return {
        'de': round(de, 1), 'a': round(a, 1), 'duree_s': round(a - de, 1),
        'requetes': len(m), 'mediane_s': centile(d, 50), 'p99_s': centile(d, 99), 'max_s': max(d, default=None),
        'au_dessus_de_5_s': sum(1 for x in d if x > 5),
        'coupures': sum(1 for x in m if x['coupure']),
        'evenements_max_s': max((x['duree_s'] for x in ev), default=None),
        'pires': sorted(({'nom': x['nom'], 'mp': x['mp'], 'duree_s': x['duree_s'], 'code': x['code'],
                          'erreur': x['erreur'], 'heure': time.strftime('%H:%M:%S', time.localtime(x['t']))}
                         for x in m if x['coupure'] or (x['nom'] != 'events' and x['duree_s'] > 5)),
                        key=lambda x: -x['duree_s'])[:12],
    }


def journal_pg(de):
    """Lignes du journal de PostgreSQL écrites pendant la passe : attentes de verrou, requêtes de
    plus de 2 s (celles du hub à part de celles de pg_dump), points de contrôle."""
    lignes = (D / 'postgres.log').read_text(errors='replace').splitlines()[de:]
    # Préfixe « date [pid] programme » : le hub (sqlx) ne donne pas de nom de programme.
    du_hub = [x for x in lignes if 'duration:' in x and re.search(r'\] +LOG:', x)]
    return {
        'attentes_de_verrou': sum('still waiting for' in x for x in lignes),
        'requetes_de_plus_de_2_s': sum('duration:' in x for x in lignes),
        'requetes_du_hub_de_plus_de_2_s': len(du_hub),
        'points_de_controle': sum('checkpoint complete' in x for x in lignes),
        'exemples': [x[:300] for x in lignes if 'still waiting for' in x][:6] + [x[:300] for x in du_hub[:12]],
    }


def passe(a):
    st = etat()
    script = Path(a.script).resolve()
    (D / 'mesures').mkdir(exist_ok=True)
    releve_f = D / 'mesures' / f'attentes-{int(time.time())}.tsv'
    lignes_avant = len((D / 'postgres.log').read_text(errors='replace').splitlines())
    avant = {f.name for f in BACKUPS.glob('hub-*.sql.gz')}
    stop = threading.Event()
    mesures, verrou, inj = [], threading.Lock(), []
    h = lancer_hub(st, a.hub)
    t0 = time.time()
    sauve = rel = None
    resultat = {'hub': str(a.hub), 'script': str(a.script), 'limites': st.get('limites', False),
                'bride': st.get('bride'), 'base': tailles(st), 'postgresql': banc.PG_BIN.parent.name}
    try:
        for m in LIAISONS:
            Liaison(h.port, m, st['jetons'][m], mesures, verrou, stop).lancer()
        threading.Thread(target=injecteur, args=(st, stop, inj), daemon=True).start()
        rel, rel_f = lancer_releve(st, releve_f)
        t_sauve, heure = prochaine_minute(a.mise_en_route + a.repos)
        sauve, journal = lancer_sauvegarde(st, script, heure)
        dire(f'hub lancé (port {h.port}) ; sauvegarde à {heure} (dans {t_sauve - time.time():.0f} s)')
        ok, t_fin = attendre_sauvegarde(sauve, t_sauve - time.time() + a.delai_sauvegarde)
        dire(f'sauvegarde {"finie" if ok else "EN ÉCHEC"} en {t_fin - t_sauve:.0f} s')
        time.sleep(a.apres)
        t_apres = time.time()
        phases = {'repos': (t_sauve - a.repos, t_sauve), 'sauvegarde': (t_sauve, t_fin),
                  'apres': (t_fin, t_apres)}
        if a.purge:
            # Un jour de lignes périmées remis en place (hors mesure), puis la purge du hub
            # rejouée seule (mêmes ordres que crates/hub/src/db.rs).
            dire('purge : un jour de lignes périmées remis en place…')
            psql(st, 'ALTER TABLE stream_qc DISABLE TRIGGER station_qc')
            try:
                inserer_jours(st, st['debut'], -1, 0)     # la veille du premier jour : périmée
            finally:
                psql(st, 'ALTER TABLE stream_qc ENABLE TRIGGER station_qc')
            time.sleep(30)
            t_p = time.time()
            psql(st, SQL_PURGE, role='hub')
            t_pf = time.time()
            dire(f'purge rejouée en {t_pf - t_p:.0f} s')
            time.sleep(max(0.0, 60 - (t_pf - t_p)))
            phases['purge'] = (t_p, max(t_pf, t_p + 60))
            resultat['purge_s'] = round(t_pf - t_p, 1)
    finally:
        t_arret = time.time()
        stop.set()
        if sauve:
            tuer(sauve)
        if rel:
            rel.terminate()
            rel.wait(timeout=10)
        code_hub = h.arreter()
    with verrou:
        mesures = list(mesures)
    copie = next((f for f in BACKUPS.glob('hub-*.sql.gz') if f.name not in avant), None)
    resultat.update({
        'sauvegarde_reussie': ok, 'sauvegarde_s': round(t_fin - t_sauve, 1),
        'copie': copie.name if copie else None, 'copie_octets': copie.stat().st_size if copie else None,
        'copie_complete': bool(copie and copie_complete(copie)),
        'phases': {n: stats(mesures, de, fin, t_arret) for n, (de, fin) in phases.items()},
        't_arret': round(t_arret, 3),
        'attentes': {}, 'journal_postgresql': journal_pg(lignes_avant),
        'insertions_qc': {'n': len(inj), 'max_s': max((x['duree_s'] for x in inj), default=None),
                          'echecs': sum(not x['ok'] for x in inj)},
        'journal_sauvegarde': (D / 'sauvegarde.log').read_text(errors='replace')[-600:],
        'code_hub': code_hub, 'requetes': mesures,
    })
    for n, (de, fin) in phases.items():
        compte, longues = lire_releve(releve_f, int(de), int(fin))
        resultat['attentes'][n] = {'par_programme': compte, 'requetes_hub_de_plus_de_5_s': longues}
    Path(a.sortie).write_text(json.dumps(resultat, ensure_ascii=False, indent=1))
    # Une copie de trop remplirait le volume d'essai : seule la dernière est gardée.
    for f in sorted(BACKUPS.glob('hub-*.sql.gz'), key=lambda p: p.stat().st_mtime)[:-1]:
        f.unlink()
    afficher(a.sortie)
    sys.exit(0 if ok else 1)


def afficher(fichier):
    r = json.loads(Path(fichier).read_text())
    arret = r.get('t_arret') or max(s['a'] for s in r['phases'].values())
    r['phases'] = {n: stats(r['requetes'], s['de'], s['a'], arret) for n, s in r['phases'].items()}
    cond = 'B (bridé, base limitée)' if r.get('bride') and r.get('limites') else \
        'A (disque rapide)' if not r.get('bride') and not r.get('limites') else \
        f'bride={r.get("bride")} limites={r.get("limites")}'
    print(f'\n== {fichier} : condition {cond} ; script {Path(r["script"]).name} ; {r["base"]}')
    print(f'   sauvegarde : {r["sauvegarde_s"]} s, copie {r["copie_octets"]} octets, '
          f'{"complète" if r["copie_complete"] else "INCOMPLÈTE"}')
    print('   phase       durée  requêtes  médiane    p99     max   >5 s  coupures')
    for n, s in r['phases'].items():
        f = lambda v: '   —  ' if v is None else f'{v:6.2f}'  # noqa: E731
        print(f'   {n:<10} {s["duree_s"]:6.0f}  {s["requetes"]:8d}  {f(s["mediane_s"])} {f(s["p99_s"])} '
              f'{f(s["max_s"])}  {s["au_dessus_de_5_s"]:5d}  {s["coupures"]:8d}')
    for n, s in r['phases'].items():
        for p in s['pires'][:5]:
            print(f'     {n} {p["heure"]} {p["mp"]} {p["nom"]} : {p["duree_s"]} s, '
                  f'{p["code"] or p["erreur"]}')
    for n, x in r['attentes'].items():
        top = ' ; '.join(f'{k} ×{v}' for k, v in list(x['par_programme'].items())[:6])
        print(f'   attentes {n} : {top or "rien"}')
    j = r['journal_postgresql']
    print(f'   PostgreSQL : {j["attentes_de_verrou"]} attente(s) de verrou, '
          f'{j.get("requetes_du_hub_de_plus_de_2_s", "?")} requête(s) du hub de plus de 2 s, '
          f'{j["points_de_controle"]} point(s) de contrôle ; '
          f'insertions QC : max {r["insertions_qc"]["max_s"]} s')


def resume(a):
    for f in a.fichiers:
        afficher(f)


def sauvegarde_seule(a):
    """Base au repos : la copie doit être complète et se restaurer avec le même nombre de lignes."""
    st = etat()
    for f in BACKUPS.glob('hub-*.sql.gz'):
        f.unlink()
    t, heure = prochaine_minute(5)
    # Cette épreuve compare chaque table, mesures comprises, après restauration.
    p, _ = lancer_sauvegarde(st, Path(a.script).resolve(), heure, detail=True)
    try:
        ok, t_fin = attendre_sauvegarde(p, t - time.time() + a.delai_sauvegarde)
    finally:
        tuer(p)
    f = derniere_copie()
    if not ok or f is None or not copie_complete(f):
        sys.exit('sauvegarde incomplète :\n' + (D / 'sauvegarde.log').read_text(errors='replace')[-800:])
    dire(f'copie {f.name} : {f.stat().st_size} octets en {t_fin - t:.0f} s, complète')
    psql(st, 'DROP DATABASE IF EXISTS restauration WITH (FORCE)', db='postgres')
    psql(st, 'CREATE DATABASE restauration OWNER hub', db='postgres')
    r = subprocess.run(f"gunzip -c {f} | {banc.PG_BIN / 'psql'} -X -q -h 127.0.0.1 -p {st['pg_port']} -U hub "
                       f"-d restauration -v ON_ERROR_STOP=1", shell=True, capture_output=True,
                       env=dict(os.environ, PGPASSWORD=st['hub_db_password']), timeout=7200)
    if r.returncode != 0:
        sys.exit('restauration en échec : ' + r.stderr.decode(errors='replace')[-600:])
    compter = ("SELECT string_agg(format('SELECT %L, count(*) FROM %I', tablename, tablename), ' UNION ALL ' "
               "ORDER BY tablename) FROM pg_tables WHERE schemaname = 'public'")
    lignes = {}
    for db in (BASE, 'restauration'):
        q = psql(st, compter, db=db).strip()
        lignes[db] = dict(x.split('|') for x in psql(st, q, db=db).strip().splitlines())
    psql(st, 'DROP DATABASE restauration WITH (FORCE)', db='postgres')
    ecarts = {t: (n, lignes['restauration'].get(t)) for t, n in lignes[BASE].items()
              if lignes['restauration'].get(t) != n}
    total = sum(int(n) for n in lignes[BASE].values())
    if ecarts or set(lignes[BASE]) != set(lignes['restauration']):
        sys.exit(f'restauration différente : {ecarts}')
    dire(f'restauration identique : {len(lignes[BASE])} tables, {total} lignes')


def arreter(_a):
    st = json.loads((D / 'etat.json').read_text()) if (D / 'etat.json').exists() else {}
    pg_arreter()
    if st.get('loop'):
        if st.get('bride'):
            try:
                bride(st, 0, 0)
            except OSError:
                pass
        subprocess.run(['umount', str(VOL)], check=False)
        subprocess.run(['losetup', '-d', st['loop']], check=False)
    for ctrl in ('memory', 'cpu'):
        if cg(ctrl).is_dir():
            try:
                cg(ctrl).rmdir()
            except OSError:
                pass
    shutil.rmtree(D, ignore_errors=True)
    dire(f'banc arrêté, {D} supprimé')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    sp = ap.add_subparsers(dest='cmd', required=True)
    p = sp.add_parser('preparer')
    p.add_argument('--hub', required=True)
    p.add_argument('--volume-go', type=int, default=0)
    p.set_defaults(f=preparer)
    p = sp.add_parser('remplir')
    p.add_argument('--jours', type=int, default=30)
    p.set_defaults(f=remplir)
    p = sp.add_parser('pg')
    p.add_argument('--limites', action='store_true')
    p.set_defaults(f=lambda a: pg_demarrer(etat(), a.limites))
    p = sp.add_parser('brider')
    p.add_argument('--ecriture', type=float, default=20)
    p.add_argument('--lecture', type=float, default=40)
    p.set_defaults(f=lambda a: bride(etat(), a.ecriture, a.lecture))
    p = sp.add_parser('debrider')
    p.set_defaults(f=lambda a: bride(etat(), 0, 0))
    p = sp.add_parser('passe')
    p.add_argument('--hub', required=True)
    p.add_argument('--script', required=True)
    p.add_argument('--sortie', required=True)
    p.add_argument('--mise-en-route', type=int, default=60)
    p.add_argument('--repos', type=int, default=120)
    p.add_argument('--apres', type=int, default=60)
    p.add_argument('--delai-sauvegarde', type=int, default=3600)
    p.add_argument('--purge', action='store_true')
    p.set_defaults(f=passe)
    p = sp.add_parser('sauvegarde')
    p.add_argument('--script', required=True)
    p.add_argument('--delai-sauvegarde', type=int, default=3600)
    p.set_defaults(f=sauvegarde_seule)
    p = sp.add_parser('resume')
    p.add_argument('fichiers', nargs='+')
    p.set_defaults(f=resume)
    p = sp.add_parser('arreter')
    p.set_defaults(f=arreter)
    a = ap.parse_args()
    a.f(a)


if __name__ == '__main__':
    main()
