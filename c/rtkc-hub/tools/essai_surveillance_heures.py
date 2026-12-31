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
    # Seul le dénominateur CRC change par rapport au Rust figé. Calcul indépendant
    # par somme des totaux de chaque fenêtre pour garder la comparaison intégrale.
    ancien_crc = 'CASE WHEN sum(frames) > 0 THEN sum(crc_errors)::float8 / sum(frames) END'
    if avant.count(ancien_crc) != 1:
        raise RuntimeError('expression CRC de référence introuvable ou ambiguë')
    avant = avant.replace(ancien_crc, 'sum(crc_errors)::float8 / NULLIF(sum(frames::bigint + crc_errors), 0)')
    sql(url, f"""
        BEGIN;
        INSERT INTO bases(mountpoint,origin)
        SELECT mp,'local' FROM unnest(ARRAY['SEUIL','REJETS','TOUT','RIEN','VIDE','LARGE','CUMUL']) AS m(mp);
        INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,
            msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,score)
        SELECT mp,now()-s*interval '1 second',10,5000,v,r,0,'{{}}','{{}}','{{}}',false,false,false,false,80
        FROM (VALUES ('SEUIL',10,99,1),('REJETS',10,1,2),('TOUT',10,0,1),('RIEN',10,100,0),
                     ('VIDE',10,0,0),('LARGE',10,2147483647,2147483647),
                     ('CUMUL',10,1,1),('CUMUL',20,98,0),('CUMUL',601,0,1)) AS cas(mp,s,v,r);
        DO $test$
        BEGIN
            IF EXISTS (
                WITH attendu(mountpoint,part) AS (VALUES ('SEUIL',0.01::float8),('REJETS',2::float8/3),
                    ('TOUT',1),('RIEN',0),('VIDE',NULL),('LARGE',0.5),('CUMUL',0.01))
                SELECT FROM attendu LEFT JOIN ({poser(apres)}) b USING(mountpoint)
                WHERE b.mountpoint IS NULL OR b.crc_ratio IS DISTINCT FROM part)
            THEN RAISE EXCEPTION 'part des rejets CRC sur dix minutes'; END IF;
        END $test$;
        ROLLBACK;
    """)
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
    # Perte de la connexion après un lot écrit, avant COMMIT. La reprise
    # sur une autre liaison doit exactement retrouver les heures à traiter.
    sql(url, "SELECT watch_preparer()")
    compte = "SELECT count(*) FROM watch_hour WHERE NOT pret"
    attente = int(sql(url, compte))
    if attente < 7 or sql(url, "BEGIN; SELECT watch_remplir(7);") != '7':
        raise RuntimeError('aucun lot à interrompre')
    if int(sql(url, compte)) != attente:
        raise RuntimeError('lot interrompu validé à tort')
    for zone in ['UTC', 'Europe/Paris', 'Asia/Kathmandu']:
        sql(url, f"""
        BEGIN;
        SET LOCAL TIME ZONE '{zone}';
        TRUNCATE watch_hour;
        INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,
            latency_ms_avg,msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,score)
        VALUES ('BORNES',now()-interval '24 hours',10,5000,10,0,10,1,
                '{{}}','{{"G":15}}','{{}}',true,false,false,false,80),
               ('BORNES',now()-interval '1 hour',10,5000,10,0,10,999,
                '{{}}','{{"G":30}}','{{}}',true,false,false,false,80);
        INSERT INTO bases(mountpoint,origin) VALUES ('BORNES','local');
        {comparaison}
        SELECT watch_preparer();
        SAVEPOINT coupe;
        SELECT watch_remplir(7);
        ROLLBACK TO coupe;
        {comparaison}
        DO $$ BEGIN
          WHILE watch_remplir(9)>0 LOOP END LOOP;
          IF NOT EXISTS (SELECT FROM watch_hour WHERE pret AND mp='PLEIN' AND effectif>0)
          THEN RAISE EXCEPTION 'cache non utilisé'; END IF;
        END $$;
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
    # Les deux occurrences locales de la même heure ne doivent pas se confondre.
    sql(url, """
        BEGIN;
        SET LOCAL TIME ZONE 'Europe/Paris';
        INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,
            latency_ms_avg,msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,score)
        SELECT 'HEURE',t,10,5000,10,0,10,v,'{}',jsonb_build_object('G',v),'{}',
               true,false,false,false,80
        FROM (VALUES (timestamptz '2024-10-27 02:15:00+02',10),
                     (timestamptz '2024-10-27 02:15:00+01',30)) AS g(t,v);
        INSERT INTO watch_hour(mp,h)
        VALUES ('HEURE','2024-10-27 02:00:00+02'),('HEURE','2024-10-27 02:00:00+01')
        ON CONFLICT DO NOTHING;
        DO $$ BEGIN
            WHILE watch_remplir(16)>0 LOOP END LOOP;
            IF NOT EXISTS (SELECT FROM watch_historique('HEURE','2024-10-27 05:45:00+01')
                           WHERE latence=20 AND satellites=20)
            THEN RAISE EXCEPTION 'passage à l’heure d’hiver'; END IF;
        END $$;
        ROLLBACK;
    """)
    print('Heure répétée et lot interrompu vérifiés')


if __name__ == '__main__':
    base = os.environ['MH_PUB_DB_URL']
    sql(base, 'CREATE DATABASE essai_surveillance')
    cible = base.rsplit('/',1)[0]+'/essai_surveillance'
    migrer_c(cible)
    verifier(cible)
