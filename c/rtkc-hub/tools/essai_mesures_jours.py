#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Passage aux partitions sur une grappe jetable, sans générateur de trafic."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_sauvegarde_vigie as banc  # noqa: E402

PG = banc.grappe_jetable()
CTL = Path(sys.argv[1]).resolve()


def sql(q):
    return banc.psql(PG, q, 'hub')


def ajouter(instant):
    sql(f"""INSERT INTO stream_qc (mountpoint,at,window_s,bytes,frames,crc_errors,epochs,
           msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,score)
           VALUES ('JOUR', {instant}, 10,250,10,0,10,'{{}}','{{}}','{{}}',true,true,true,true,98);
           INSERT INTO stream_sky (mountpoint,at,window_s,sats,suite)
           VALUES ('JOUR',{instant},60,'[]','{{}}')""")


def versions():
    return sql("SELECT max(version) FROM _sqlx_migrations WHERE success")


def empreintes():
    return [sql(f"SELECT md5(string_agg(s::text,'' ORDER BY id)) FROM {table} s")
            for table in ('stream_qc', 'stream_sky')] + [sql("SELECT qc_seq FROM station_state WHERE mountpoint='JOUR'")]


def attente(q):
    fin = time.monotonic() + 15
    while sql(q) != 't':
        if time.monotonic() > fin:
            raise TimeoutError('verrou de simulation absent')
        time.sleep(0.05)


def jouer(r):
    banc.psql(PG, 'CREATE ROLE hub LOGIN SUPERUSER')
    banc.psql(PG, 'CREATE DATABASE hub OWNER hub')
    banc.installer(r, PG)
    env = banc.configuration(r, PG, banc.banc.port_libre(), banc.banc.port_libre(), None)
    anc = r / 'avant'
    anc.mkdir()
    for f in Path(env['MH_MIGRATIONS_DIR']).glob('*.sql'):
        if int(f.name.split('_', 1)[0]) < 221:
            shutil.copyfile(f, anc / f.name)
    subprocess.run([CTL, 'migrate'], env=dict(env, MH_MIGRATIONS_DIR=str(anc)), cwd=r, check=True, timeout=120)
    avant = versions()
    sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('JOUR','local','active')")
    ajouter("date_trunc('day',now(),'UTC') - interval '20 minutes'")
    initial = empreintes()
    fichiers = sql("SELECT pg_relation_filenode('stream_qc'),pg_relation_filenode('stream_sky')")
    if '0221_mesures_jours.sql' not in os.listdir(env['MH_MIGRATIONS_DIR']):
        subprocess.run([CTL, 'migrate'], env=env, cwd=r, check=True, timeout=120)
        assert sql("SELECT count(*) FROM pg_partition_tree('stream_qc') WHERE isleaf") != '0', 'Pas de partition'
    # Le premier ALTER commence, puis le déclencheur du banc attend juste après
    # la création du parent. Interrompre la commande à cet instant précis.
    sql("""CREATE FUNCTION attendre_migration() RETURNS event_trigger LANGUAGE plpgsql AS $$
            BEGIN IF to_regclass('stream_qc_part_avant') IS NOT NULL AND
                EXISTS(SELECT FROM pg_class WHERE oid=to_regclass('stream_qc') AND relkind='p')
                THEN PERFORM pg_sleep(60); END IF; END $$;
            CREATE EVENT TRIGGER attendre_migration ON ddl_command_end WHEN TAG IN ('CREATE TABLE')
                EXECUTE FUNCTION attendre_migration()""")
    p = subprocess.Popen([CTL, 'migrate'], cwd=r, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        critere = "datname='hub' AND usename='hub' AND wait_event='PgSleep' AND pid<>pg_backend_pid()"
        attente(f'SELECT count(*)=1 FROM pg_stat_activity WHERE {critere}')
        assert sql(f'SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE {critere}') == 't'
        p.communicate(timeout=20)
        assert p.returncode == 1
    finally:
        if p.poll() is None:
            p.terminate()
            p.wait(timeout=15)
        sql('DROP EVENT TRIGGER attendre_migration; DROP FUNCTION attendre_migration()')
    assert versions() == avant and empreintes() == initial
    assert sql("SELECT to_regclass('stream_qc_part_avant') IS NULL AND to_regclass('mesures_jours') IS NULL") == 't'
    print('Migration interrompue en cours de transaction. Historique intégral retrouvé.')
    subprocess.run([CTL, 'migrate'], env=env, cwd=r, check=True, timeout=120)
    assert int(versions()) >= 222 and empreintes() == initial
    assert fichiers == sql("SELECT pg_relation_filenode('stream_qc_part_avant'),pg_relation_filenode('stream_sky_part_avant')")
    print('Deux tables conservées en place. Données et numéro de fenêtre inchangés.')
    debut = "date_trunc('day',now(),'UTC')"
    ajouter(debut)
    ajouter(debut + " + interval '1 day' - interval '1 microsecond'")
    ajouter(debut + " + interval '1 day'")
    ajouter(debut + " + interval '9 days'")
    assert sql("SELECT qc_seq FROM station_state WHERE mountpoint='JOUR'") == str(int(initial[2])+4)
    for table in ('stream_qc','stream_sky'):
        assert sql(f"SELECT count(*) FROM {table}_part_reste") == '1'
        assert sql(f"SELECT count(DISTINCT tableoid) FROM {table}") == '4'
        assert sql(f"SELECT count(DISTINCT id) FROM {table}") == '5'
    assert sql("SELECT count(*) FROM watch_hour WHERE mp='JOUR' AND NOT pret") != '0'
    print('Minuit UTC, réserve, déclencheur, séquence et cache des heures vérifiés.')
    # Sur la copie jetable, remettre le début du calendrier 60 jours en arrière
    # dans le modèle vide pour éprouver une journée révolue sans changer l’horloge.
    banc.psql(PG, 'CREATE DATABASE hub_restauration OWNER hub TEMPLATE hub')
    def modele(texte):
        return banc.psql(PG, texte, 'hub_restauration')
    modele("""TRUNCATE stream_qc,stream_sky;
          DO $$ DECLARE nom text; BEGIN FOR nom IN
          SELECT relname FROM pg_class WHERE relname ~ '^stream_(qc|sky)_part_[0-9]{8}$' AND relispartition LOOP
          EXECUTE format('DROP TABLE %I',nom); END LOOP; END $$;
          DELETE FROM mesures_jours WHERE NOT historique;
          SELECT mesures_modele(current_date-60, ARRAY[current_date-31,current_date-30,current_date-29]);
          INSERT INTO stream_sky (mountpoint,at,window_s,sats,suite)
          SELECT 'JOUR', (current_date-i)::timestamp AT TIME ZONE 'UTC',60,'[]','{}' FROM generate_series(29,31) i""")
    assert modele("SELECT mesures_entretenir(30)") == '1'
    assert modele("SELECT count(*) FROM stream_sky") == '2'
    assert modele("SELECT count(*) FROM mesures_jours WHERE jour=current_date-31") == '0'
    assert modele("SELECT mesures_entretenir(30)") == '0'
    print('Jour entièrement échu retiré. Jour entamé et jour suivant conservés. Deuxième passage sans effet.')


with tempfile.TemporaryDirectory(prefix='mesures-jours-') as d:
    jouer(Path(d) / 'hub')
