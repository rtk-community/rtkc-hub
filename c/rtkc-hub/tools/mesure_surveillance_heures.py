#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Chronomètre la lecture puis le tour de diagnostic, sans pile de services ni clients.
Depuis c/rtkc-hub : make mesure-surveillance-heures
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from essai_surveillance_heures import migrer_c, requetes, sql


def mesurer():
    source = os.environ['MH_PUB_DB_URL']
    if shutil.disk_usage(os.environ['MH_PUB_DB_DOSSIER']).free < 60 * 1024**3:
        sys.exit('Espace libre insuffisant pour la mesure isolée')
    sql(source, 'CREATE DATABASE mesure_heures')
    cible = source.rsplit('/',1)[0]+'/mesure_heures'
    migrer_c(cible)
    ancien, nouveau = requetes()
    # La série se répète à l'identique, à la seconde près, chaque heure.
    # Les 24 h existent aussi en détail dans une table étroite temporaire.
    # La mesure exclut le remplissage et les interactions avec des services.
    commandes = """
    SET TIME ZONE 'UTC';
    SET statement_timeout='5min';
    SET max_parallel_workers_per_gather=0;
    SET maintenance_work_mem='256MB';
    CREATE SCHEMA mesure;
    ALTER DATABASE mesure_heures SET search_path=mesure,public;
    SET search_path=mesure,public;
    CREATE UNLOGGED TABLE stream_qc (
        mountpoint text, at timestamptz, latency_ms_avg float8, frames integer, crc_errors integer,
        epochs integer, window_s integer, sats jsonb, pos_dev_m float8
    );
    CREATE TEMP TABLE profil AS SELECT k, (k%163)::float8 latence FROM generate_series(1,360) g(k);
    CREATE UNLOGGED TABLE noms AS
    SELECT i, 'SIM'||lpad(i::text,5,'0') mp FROM generate_series(1,10000) g(i);
    BEGIN;
    INSERT INTO stream_qc
    SELECT mp, now()-h*interval '1 hour'-k*interval '10 seconds',latence,30,0,10,10,
           '{"G":9,"R":6}',0.0
    FROM noms CROSS JOIN generate_series(0,23) g(h) CROSS JOIN profil;
    CREATE INDEX ON stream_qc(mountpoint,at DESC);
    ANALYZE stream_qc;
    INSERT INTO watch_hour(mp,h,pret,latences,satellites,effectif)
    SELECT mp, date_trunc('hour',now())-r*interval '1 hour',true,
           ARRAY(SELECT latence FROM profil),5400,360
    FROM noms CROSS JOIN generate_series(1,23) g(r);
    ANALYZE watch_hour;
    COMMIT;
    """
    sql(cible, commandes)
    for bas, haut in [(0,1500),(1500,5000),(5000,10000)]:
        commandes = f"""
        INSERT INTO bases(mountpoint,origin)
        SELECT mp,'local' FROM noms WHERE i>{bas} AND i<={haut};
        ANALYZE bases;
        UPDATE watch_config SET enabled=true;
        """
        if bas == 0:
            commandes += f"""
            DO $$ BEGIN
              IF EXISTS (WITH a AS ({ancien}), b AS ({nouveau})
                (SELECT * FROM a WHERE mountpoint='SIM00001' EXCEPT ALL
                 SELECT * FROM b WHERE mountpoint='SIM00001'))
              THEN RAISE EXCEPTION 'jeu incohérent'; END IF;
            END $$;
            """
        commandes += f"""
        DO $$
        DECLARE debut timestamptz := clock_timestamp(); n bigint;
        BEGIN
            PERFORM watch_preparer();
            PERFORM q.* FROM ({nouveau}) q;
            GET DIAGNOSTICS n=ROW_COUNT;
            IF n <> {haut} THEN RAISE EXCEPTION 'effectif incorrect'; END IF;
            RAISE NOTICE 'lecture de % bases en %',n,clock_timestamp()-debut;
        END $$;
        """
        sql(cible, commandes.replace('$1','30').replace('$2','0.5::float8'))
        subprocess.run([sys.argv[1]], env=os.environ | {'MH_PUB_DB_URL': cible}, check=True)


if __name__ == '__main__':
    mesurer()
