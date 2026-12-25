#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vérifie la requête des sorties, sur tables temporaires uniquement."""
import ast
import os
from pathlib import Path
import subprocess

source = (Path(__file__).resolve().parents[1] / 'src/routes_corrections.c').read_text()
bloc = source.split('#define CORR_OUTPUTS', 1)[1].split('\n\n', 1)[0]
requete = ''.join(ast.literal_eval(l.strip().removesuffix(chr(92)).strip())
                  for l in bloc.splitlines()[1:])
sql = """
BEGIN;
CREATE TEMP TABLE sessions(mountpoint text,kind text,started_at timestamptz);
CREATE TEMP TABLE traffic_minutes(minute timestamptz PRIMARY KEY);
CREATE TEMP TABLE traffic(minute timestamptz,mountpoint text,rx_bytes bigint);
CREATE TEMP TABLE ssr_config(enabled bool,output_mountpoint text,ginan_enabled bool,ginan_mountpoint text);
CREATE TEMP TABLE transform_rules(target_mount text,enabled bool,status text,status_at timestamptz);
INSERT INTO transform_rules VALUES ('T',true,'actif',now()-interval '10 seconds');
INSERT INTO traffic_minutes SELECT date_trunc('minute',now())-i*interval '1 minute' FROM generate_series(0,2) i;
INSERT INTO traffic SELECT minute,'T',0 FROM traffic_minutes;
CREATE TEMP VIEW resultats AS SELECT (""" + requete + """) -> 'tr' AS bilan;
CREATE FUNCTION pg_temp.verifier(cause text) RETURNS void AS $$
BEGIN
 IF (SELECT bilan::jsonb FROM resultats) IS DISTINCT FROM jsonb_build_object(cause,1)
 THEN RAISE EXCEPTION 'cause attendue %, obtenu %',cause,(SELECT bilan FROM resultats);
 END IF;
END $$ LANGUAGE plpgsql;
SELECT pg_temp.verifier('ok');
INSERT INTO sessions VALUES ('T','source',now()-interval '10 minutes');
SELECT pg_temp.verifier('tr_no_output');
INSERT INTO sessions VALUES ('T','source_fetcher',now()-interval '30 seconds');
SELECT pg_temp.verifier('ok');
DELETE FROM sessions WHERE kind='source_fetcher';
UPDATE traffic SET rx_bytes=1 WHERE minute=date_trunc('minute',now())-interval '2 minutes';
SELECT pg_temp.verifier('ok');
DELETE FROM traffic;
SELECT pg_temp.verifier('tr_no_output');
DELETE FROM traffic_minutes WHERE minute<date_trunc('minute',now())-interval '1 minute';
SELECT pg_temp.verifier('ok');
UPDATE traffic_minutes SET minute=minute-interval '1 hour';
SELECT pg_temp.verifier('tr_stale');
INSERT INTO traffic SELECT minute,'T',100 FROM traffic_minutes;
SELECT pg_temp.verifier('tr_stale');
UPDATE traffic_minutes SET minute=minute+interval '1 hour';
SELECT pg_temp.verifier('ok');
UPDATE transform_rules SET status_at=now()-interval '181 seconds';
SELECT pg_temp.verifier('tr_stale');
ROLLBACK;
"""
subprocess.run(['psql', '-X', '-q', '-v', 'ON_ERROR_STOP=1', os.environ['MH_PUB_DB_URL']],
               input=sql, text=True, check=True)
print('Sorties transformées · dix états vérifiés')
