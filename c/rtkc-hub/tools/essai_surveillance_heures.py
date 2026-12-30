#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare toutes les entrées du diagnostic dans un même instantané PostgreSQL."""
import ast
import os
from pathlib import Path
import re
import subprocess
import sys

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from rust_fige import migrer_c

SRC = ICI.parent/'src'


def requetes():
    octets = (SRC/'sql_rust.h').read_text().split('SQL_WATCH_RUN_ONCE[] = {')[1].split('};')[0]
    ancien = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', octets)).decode().rstrip('\0')
    nouveau = ''.join(ast.literal_eval(s.strip().rstrip('\\').strip())
                      for s in (SRC/'sql_surveillance.h').read_text().splitlines()
                      if s.strip().startswith('"'))
    return ancien, nouveau


def sql(url, texte):
    return subprocess.run(['psql', '-XAtq', '-v', 'ON_ERROR_STOP=1', url],
                          input=texte, text=True, check=True, stdout=subprocess.PIPE).stdout.strip()


def verifier(url):
    avant, apres = requetes()
    def poser(q):
        return q.replace('$1', '30').replace('$2', '0.5::float8')
    comparaison = f"""
    DO $test$
    BEGIN
        IF EXISTS (WITH a AS ({poser(avant)}), b AS ({poser(apres)})
                   (TABLE a EXCEPT ALL TABLE b) UNION ALL (TABLE b EXCEPT ALL TABLE a))
        THEN RAISE EXCEPTION 'écart de diagnostic'; END IF;
    END $test$;
    """
    sql(url, """
        INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,
            latency_ms_avg,msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,score)
        SELECT mp, now()-k*interval '10 seconds', 10, 5000, k%11, k%2, k%10,
               CASE WHEN k%13<>0 THEN k%377 END,'{}',
               CASE WHEN k%3=0 THEN '{}' ELSE jsonb_build_object('G',k%12,'R',5) END,
               '{}',true,false,false,false,80
        FROM (VALUES ('TROUS'),('PLEIN')) AS m(mp), generate_series(0,9000) g(k)
        WHERE mp='PLEIN' OR k%7=3 AND k NOT BETWEEN 2000 AND 6000;
        INSERT INTO bases(mountpoint,origin,qc_enabled)
        VALUES ('NEUVE','local',true),('TROUS','proxy',true),('PLEIN','proxy',true);
        ANALYZE stream_qc;
    """)
    # Une installation déjà peuplée, puis interruption du calcul et reprise en petits lots.
    for zone in ['UTC', 'Europe/Paris', 'Asia/Kathmandu']:
        sql(url, f"""
        BEGIN;
        SET LOCAL TIME ZONE '{zone}';
        TRUNCATE watch_hour;
        {comparaison}
        SELECT watch_preparer();
        SAVEPOINT coupe;
        SELECT watch_remplir(7);
        ROLLBACK TO coupe;
        {comparaison}
        DO $$ BEGIN WHILE watch_remplir(9)>0 LOOP END LOOP; END $$;
        {comparaison}
        INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,
            latency_ms_avg,msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,score)
        VALUES ('NEUVE',now()-interval '6 hours',10,5000,10,0,10,101,
                '{{}}','{{"G":15}}','{{}}',true,false,false,false,80);
        {comparaison}
        UPDATE stream_qc SET latency_ms_avg=50000, sats='{{"G":80}}'
            WHERE mountpoint='PLEIN' AND at < now()-interval '6 hours';
        DELETE FROM stream_qc WHERE mountpoint='TROUS' AND at < now()-interval '3 hours';
        {comparaison}
        UPDATE stream_qc SET mountpoint='NEUVE', at=at+interval '2 hours'
            WHERE mountpoint='PLEIN' AND at < now()-interval '12 hours';
        DELETE FROM station_state WHERE mountpoint='TROUS';
        UPDATE bases SET mountpoint='RENOMMEE' WHERE mountpoint='TROUS';
        DELETE FROM bases WHERE mountpoint='PLEIN';
        {comparaison}
        SELECT watch_preparer();
        DO $$ BEGIN WHILE watch_remplir(4)>0 LOOP END LOOP; END $$;
        {comparaison}
        TRUNCATE stream_qc;
        {comparaison}
        ROLLBACK;
        """)
        print(zone, '7 comparaisons exactes')


if __name__ == '__main__':
    base = os.environ['MH_PUB_DB_URL']
    sql(base, 'CREATE DATABASE essai_surveillance')
    cible = base.rsplit('/',1)[0]+'/essai_surveillance'
    migrer_c(cible)
    verifier(cible)
