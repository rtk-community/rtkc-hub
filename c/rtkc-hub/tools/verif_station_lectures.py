#!/usr/bin/env python3
"""Les lectures d'une Station ne dépendent ni du disque, ni d'un verrou, ni de l'historique.

Constat d'origine (docs/exploitation/coupure-nuit-0230.md) : pendant la sauvegarde de nuit, le
disque de la base est saturé et les Stations n'ont plus de réponse du hub à temps. Quatre causes
dans le hub, chacune vérifiée ici sur le hub Rust ET sur le hub C, en boîte noire :

  1. chaque lecture d'une Station réécrivait la ligne des compteurs de sa base (`counters`) : elle
     attendait donc le disque, et le verrou de cette ligne ;
  2. les octets d'une génération étaient recomptés à chaque lecture sur toutes ses fenêtres QC ;
  3. la date de dernier usage du jeton et la télémétrie attendaient la confirmation du disque ;
  4. la dernière télémétrie par base (contexte du réseau) parcourait tout l'historique.

« Le disque ne confirme plus » est reproduit sans disque lent : PostgreSQL est réglé pour attendre
une réplique qui n'existe pas (`synchronous_standby_names`), ce qui bloque toute validation
ordinaire et laisse passer les lectures et les validations « sans attente ».

    python3 -I tools/verif_station_lectures.py --rust …/backoffice --c build/mh-backoffice-san

Le banc (PostgreSQL local sur 127.0.0.1, base modèle) est préparé ici s'il ne l'est pas, dans
BANC_DIR (défaut /var/tmp/hubc-lectures), et arrêté à la fin. Code de sortie : 0 si tout passe.
"""
import argparse
import http.client
import json
import os
import re
import subprocess
import sys
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[2]
os.environ.setdefault('BANC_DIR', '/var/tmp/hubc-lectures')
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

DELAI = 3.0     # une réponse plus lente que cela « attend » quelque chose
ANCIENNE_TELEMETRIE = """SELECT DISTINCT ON (mountpoint) mountpoint, at, data->'agents' AS agents FROM telemetry
 WHERE at > now() - interval '15 minutes' AND data ? 'agents' ORDER BY mountpoint, at DESC"""
FENETRE = ("INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats,"
           " bands, has_1005, has_1033, has_1230, has_eph, score) VALUES ('LECT', 10, {octets}, 5, 0, 10,"
           " '{{}}', '{{}}', '{{}}', true, true, true, true, 90)")


def appel(port, methode, chemin, jeton, corps=None, entetes=None, delai=DELAI):
    """Rend (code ou None si le délai est dépassé, json, durée)."""
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=delai)
    t0 = time.time()
    try:
        h = {'Accept': 'application/json', 'Authorization': f'Bearer {jeton}'}
        data = None
        if corps is not None:
            data = json.dumps(corps).encode()
            h['Content-Type'] = 'application/json'
        h.update(entetes or {})
        c.request(methode, chemin, body=data, headers=h)
        r = c.getresponse()
        b = r.read()
        try:
            return r.status, json.loads(b) if b else None, time.time() - t0
        except ValueError:
            return r.status, None, time.time() - t0
    except OSError:
        return None, None, time.time() - t0
    finally:
        c.close()


class Session:
    """Une session psql gardée ouverte : tient un verrou jusqu'à `fermer`."""

    def __init__(self, st, db, sql):
        self.p = subprocess.Popen(
            [str(banc.PG_BIN / 'psql'), '-X', '-h', '127.0.0.1', '-p', str(st['pg_port']), '-U', 'postgres',
             '-d', db, '-Atq', '-v', 'ON_ERROR_STOP=1'],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            env=dict(os.environ, PGPASSWORD=st['pg_super_password']))
        self.p.stdin.write(f"BEGIN; {sql}; SELECT 'tenu';\n".encode())
        self.p.stdin.flush()
        for ligne in self.p.stdout:
            if ligne.strip() == b'tenu':
                return
        raise RuntimeError(f'verrou non pris : {sql}')

    def fermer(self):
        try:
            self.p.stdin.write(b'ROLLBACK;\n\\q\n')
            self.p.stdin.flush()
            self.p.wait(timeout=10)
        except (OSError, subprocess.TimeoutExpired):
            self.p.kill()


def requete_flotte():
    """La requête « dernière télémétrie par base » telle qu'elle est écrite dans le hub Rust."""
    texte = (RACINE / 'crates/hub/src/fleet.rs').read_text()
    m = [x for x in re.findall(r'"((?:[^"\\]|\\.)*)"', texte, re.S) if "data->'agents'" in x and 'telemetry' in x]
    if len(m) != 1:
        raise RuntimeError('requête de télémétrie de fleet.rs introuvable')
    return m[0]


def verifier(cote, binaire, st, bilan):
    def note(ok, quoi, detail=''):
        bilan.append(ok)
        print(f'  {"ok   " if ok else "ÉCHEC"} {cote} : {quoi}{" — " + detail if detail else ""}', flush=True)

    db = f'lectures_{cote}'
    sql = lambda q: banc.psql(st, db, q).strip()   # noqa: E731
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    rc = banc.BANC_DIR / 'lectures' / cote
    rc.mkdir(parents=True, exist_ok=True)
    port = banc.port_libre()
    h = banc.Hub(cote, Path(binaire).resolve(), banc.env_hub(st, db, port, rc), port, rc,
                 extra_env={'HUB_STATION_QUOTA_PER_MIN': '1000'})
    verrou = None
    try:
        h.attendre(120)
        sql("INSERT INTO bases (mountpoint, origin, state, identifier, country, network, lat, lon, qc_enabled)"
            " VALUES ('LECT', 'local', 'active', 'Lect', 'FRA', '', 45.1, 4.2, true),"
            " ('AUTRE', 'local', 'active', 'Autre', 'FRA', '', 45.2, 4.3, true)")
        code, v, _ = appel(port, 'POST', '/api/v1/auth/login', '', {'username': 'admin',
                                                                    'password': st['admin_password']}, delai=30)
        code, v, _ = appel(port, 'POST', '/api/v1/bases/LECT/station-tokens', v['token'],
                           {'scopes': ['status:read', 'telemetry:write']}, delai=30)
        if code != 200:
            raise RuntimeError(f'jeton de station : {code} {v}')
        jeton = v['token']
        gen = lambda: appel(port, 'GET', '/api/v1/station/generations', jeton)   # noqa: E731
        octets = lambda v: [g.get('bytes') for g in (v or {}).get('generations', []) if g['kind'] == 'source']  # noqa: E731

        # 2. Octets des générations : justes, et lus sans relire les fenêtres.
        for o in (100, 200, 300):
            sql(FENETRE.format(octets=o))
        code, v, _ = gen()
        note(code == 200 and octets(v) == [600], 'octets de la génération : somme de ses fenêtres',
             f'{code} {octets(v)}')
        sql("SELECT station_new_generation('LECT', 'source', 'essai')")
        sql(FENETRE.format(octets=50))
        code, v, _ = gen()
        note(code == 200 and octets(v) == [50, 600], 'nouvelle génération : chacune garde ses octets',
             f'{code} {octets(v)}')
        source = (v or {}).get('source_generation')
        verrou = Session(st, db, 'LOCK TABLE stream_qc IN ACCESS EXCLUSIVE MODE')
        code, v, d = gen()
        verrou.fermer()
        verrou = None
        note(code == 200 and octets(v) == [50, 600],
             'générations lues sans relire les fenêtres QC (table verrouillée)', f'{code} en {d:.1f} s')

        # 1. Une lecture ne réécrit pas la ligne des compteurs et n'attend pas son verrou.
        ligne = "SELECT ctid::text || ' ' || xmin::text FROM station_state WHERE mountpoint = 'LECT'"
        avant = sql(ligne)
        lectures = ['/api/v1/station/generations', '/api/v1/station/events?wait_s=0',
                    '/api/v1/station/position-check', '/api/v1/station/metadata']
        codes = [appel(port, 'GET', p, jeton)[0] for p in lectures]
        note(sql(ligne) == avant and None not in codes, 'les lectures ne réécrivent pas la ligne des compteurs',
             f'{avant} → {sql(ligne)}, codes {codes}')
        verrou = Session(st, db, "SELECT 1 FROM station_state WHERE mountpoint = 'LECT' FOR UPDATE")
        r = [appel(port, 'GET', p, jeton) for p in lectures[:2]]
        verrou.fermer()
        verrou = None
        note(all(c == 200 for c, _, _ in r), 'les lectures n\'attendent pas le verrou de la ligne des compteurs',
             ', '.join(f'{c} en {d:.1f} s' for c, _, d in r))

        # 3. Le disque ne confirme plus : lectures, dernier usage du jeton et télémétrie passent.
        sql("UPDATE station_tokens SET last_used_at = NULL")
        banc.psql(st, 'postgres', "ALTER SYSTEM SET synchronous_standby_names = 'absente'")
        banc.psql(st, 'postgres', 'SELECT pg_reload_conf()')
        time.sleep(1)
        try:
            r = [appel(port, 'GET', p, jeton) for p in lectures[:2]]
            note(all(c == 200 for c, _, _ in r), 'disque muet : les lectures répondent',
                 ', '.join(f'{c} en {d:.1f} s' for c, _, d in r))
            note(sql("SELECT count(*) FROM station_tokens WHERE last_used_at IS NOT NULL") == '1',
                 'disque muet : dernier usage du jeton noté sans attendre')
            cle = str(uuid.uuid4())
            corps = {'api_version': '1.0', 'mountpoint': 'LECT', 'sample_id': cle, 'time_scale': 'UTC',
                     'observed_at_utc': datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%S.%f')[:-3] + 'Z',
                     'host': {'cpu_pct': 10.0}}
            code, v, d = appel(port, 'POST', '/api/v1/station/telemetry', jeton, corps,
                               {'Idempotency-Key': cle, 'If-Match': f'"{source}"'})
            note(code == 202 and sql("SELECT count(*) FROM telemetry WHERE mountpoint = 'LECT'") == '1',
                 'disque muet : télémétrie acceptée et enregistrée',
                 f'{code} en {d:.1f} s' + (f' {v}' if code != 202 else ''))
        finally:
            banc.psql(st, 'postgres', 'ALTER SYSTEM RESET synchronous_standby_names')
            banc.psql(st, 'postgres', 'SELECT pg_reload_conf()')
            time.sleep(1)

        # 4. Dernière télémétrie par base : mêmes lignes que l'ancienne requête, sans parcourir
        #    l'historique (60 000 lignes anciennes ajoutées).
        if cote == 'rust':
            nouvelle = requete_flotte()
            sql("""INSERT INTO telemetry (mountpoint, at, data) VALUES
                     ('LECT', now() - interval '5 minutes', '{"agents": {"n": 1}}'),
                     ('LECT', now() - interval '1 minute', '{"agents": {"n": 2}}'),
                     ('LECT', now() - interval '10 seconds', '{"sans": true}'),
                     ('AUTRE', now() - interval '20 minutes', '{"agents": {"n": 3}}');
                   INSERT INTO telemetry (mountpoint, at, data)
                   SELECT m, now() - interval '1 hour' - g * interval '1 minute', '{"agents": {"n": 0}}'
                     FROM generate_series(1, 30000) g, unnest(ARRAY['LECT', 'AUTRE']) m;
                   ANALYZE telemetry""")
            lignes = lambda q: sql(f"SELECT string_agg(mountpoint || ' ' || agents::text, ';' ORDER BY mountpoint)"  # noqa: E731
                                   f" FROM ({q}) x")
            a, n = lignes(ANCIENNE_TELEMETRIE), lignes(nouvelle)
            note(a == n == 'LECT {"n": 2}', 'télémétrie par base : mêmes lignes que l\'ancienne requête', f'{a} / {n}')
            plan = json.loads(sql(f'EXPLAIN (ANALYZE, BUFFERS, FORMAT JSON) {nouvelle}'))[0]['Plan']
            blocs = plan.get('Shared Hit Blocks', 0) + plan.get('Shared Read Blocks', 0)
            ancien = json.loads(sql(f'EXPLAIN (ANALYZE, BUFFERS, FORMAT JSON) {ANCIENNE_TELEMETRIE}'))[0]['Plan']
            avant = ancien.get('Shared Hit Blocks', 0) + ancien.get('Shared Read Blocks', 0)
            note(blocs <= 100, 'télémétrie par base : lue sans parcourir l\'historique',
                 f'{blocs} blocs lus (ancienne requête : {avant}, PostgreSQL {banc.PG_BIN.parent.name})')
    finally:
        if verrou:
            verrou.fermer()
        h.arreter()
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', help='hub C (mh-backoffice) ; sans lui, seul le hub Rust est vérifié')
    a = ap.parse_args()
    prepare_ici = not (banc.BANC_DIR / 'etat.json').exists()
    if prepare_ici:
        banc.preparer(argparse.Namespace(rust=Path(a.rust).resolve()))
    bilan = []
    try:
        st = banc.etat()
        for cote, binaire in (('rust', a.rust), ('c', a.c)):
            if binaire:
                verifier(cote, binaire, st, bilan)
    finally:
        if prepare_ici:
            banc.arreter(None)
    print(f'{sum(bilan)} vérifications réussies sur {len(bilan)}')
    sys.exit(0 if bilan and all(bilan) else 1)


if __name__ == '__main__':
    main()
