#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Suivi de connexions fabriquées dans une grappe éphémère, sans sockets de caster."""
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from essai_surveillance_heures import migrer_c, sql


def base(nom, n):
    source = os.environ['MH_PUB_DB_URL']
    sql(source, 'CREATE DATABASE '+nom)
    cible = source.rsplit('/',1)[0]+'/'+nom
    migrer_c(cible)
    sql(cible, f"""INSERT INTO bases(mountpoint,origin)
        SELECT 'B'||i, 'local' FROM generate_series(1,{n}) i;""")
    return cible


def session(i, nom, source=True, octets=100, seconde=0):
    return dict(id=i, type='source' if source else 'client', mountpoint=nom,
                received_bytes=octets if source else 0, sent_bytes=0 if source else octets,
                start=f'2025-01-01T10:00:{seconde:02d}Z')


def jouer(url, tours, erreur=False):
    texte = ''.join(json.dumps(dict(enumerate(t)))+'\n' for t in tours)
    proc = subprocess.run([sys.argv[1]], env=os.environ | {'MH_PUB_DB_URL': url},
                          input=texte, text=True, capture_output=True)
    print(proc.stdout, end='')
    if proc.returncode != int(erreur) or 'runtime error:' in proc.stderr or 'Sanitizer' in proc.stderr:
        raise RuntimeError(proc.stderr[-1500:] or 'sortie incorrecte')
    return proc.stderr


def essai():
    url = base('suivi', 3)
    sql(url, """
        CREATE TABLE ordres (nom text);
        CREATE FUNCTION noter() RETURNS trigger LANGUAGE plpgsql AS $$
        BEGIN INSERT INTO ordres VALUES (TG_TABLE_NAME); RETURN NULL; END $$;
        CREATE TRIGGER noter_s AFTER INSERT ON sessions FOR EACH STATEMENT EXECUTE FUNCTION noter();
        CREATE TRIGGER noter_v AFTER INSERT ON traffic FOR EACH STATEMENT EXECUTE FUNCTION noter();
        CREATE TRIGGER noter_b AFTER UPDATE OF last_seen_at ON bases FOR EACH STATEMENT EXECUTE FUNCTION noter();
    """)
    a = [session(1,'B1'),session(2,'B2'),session(3,'B2',False),session(4,'B1',False)]
    a[2].update(user_agent='Test "é" \\', position=dict(lat=46.02,lon=0.15), port=321,
                ip='127.0.0.1', tcp_info=dict(rtt=125))
    b = [session(1,'B1',octets=160),session(2,'B2',octets=5,seconde=10),
         session(3,'B2',False,140),session(5,None,False)]
    c = [session(1,'B1',octets=10),session(2,'B2',octets=15,seconde=10),
         session(3,'B2',False,160),session(5,'B3',False,130)]
    jouer(url,[a,b,c])
    etat = sql(url, """SELECT caster_id, mountpoint, ended_at IS NULL,received_bytes,sent_bytes
         FROM sessions ORDER BY caster_id,id;
         SELECT mountpoint,sum(rx_bytes),sum(tx_bytes),max(clients_max)
         FROM traffic GROUP BY mountpoint ORDER BY mountpoint;
         SELECT port,ip,user_agent,lat,lon FROM sessions WHERE caster_id=3;""")
    print(etat)
    if etat != '\n'.join(['1|B1|t|10|0','2|B2|f|100|0','2|B2|t|15|0','3|B2|t|0|160',
                           '4|B1|f|0|100','5|B3|t|0|130','B1|60|0|1','B2|10|60|1',
                           'B3|0|30|1','321|127.0.0.1|Test "é" \\|46.02|0.15']):
        raise RuntimeError('sessions ou volumes différents')
    ordres = sql(url, 'TABLE ordres')
    if ordres.splitlines() != ['bases','sessions','traffic']*3:
        raise RuntimeError('ordre ou nombre de requêtes incorrect\n'+ordres)
    jouer(url, [[session(8,'B1'),session(8,'B2',octets=130)]])
    if sql(url, 'SELECT mountpoint FROM sessions WHERE ended_at IS NULL') != 'B2':
        raise RuntimeError('dernier doublon perdu')
    print('Reconnexion, disparition, compteurs, ordre et doublon vérifiés')


def refus():
    url = base('refus', 5)
    sql(url, """ALTER TABLE sessions ADD CHECK (caster_id<>2);
                ALTER TABLE traffic ADD CHECK (mountpoint<>'B4');""")
    journal = jouer(url, [[session(i,'B'+str(i)) for i in range(1,6)]], erreur=True)
    if ('session' not in journal or 'trafic' not in journal
            or sql(url, 'SELECT count(*) FROM bases WHERE last_seen_at IS NOT NULL') != '5'
            or sql(url, 'SELECT caster_id FROM sessions ORDER BY 1') != '1\n3\n4\n5'
            or sql(url, 'SELECT mountpoint FROM traffic ORDER BY 1') != 'B1\nB3\nB5'):
        raise RuntimeError('mauvaise isolation des refus\n'+journal[-800:])
    print('Deux refus signalés, sessions et volumes suivants présents')


def mesure(n):
    url = base('mesure'+str(n), n)
    net = [session(i,'B'+str(i)) for i in range(1,n+1)]
    net += [session(n+i,'B'+str(1+i%n),False) for i in range(1,10001)]
    print(n, 'bases, 10 000 rovers')
    suite = [s | {('received_bytes' if s['type']=='source' else 'sent_bytes'):200} for s in net]
    journal = jouer(url, [net,suite])
    if (journal.count('WARN') or sql(url,'SELECT count(*) FROM sessions') != str(n+10000)
            or sql(url,'SELECT sum(rx_bytes),sum(tx_bytes) FROM traffic') != f'{n*100}|1000000'):
        raise RuntimeError(journal[-1000:] or 'bilan incorrect')


if __name__ == '__main__':
    if '--mesure' in sys.argv:
        for nombre in (1500,10000):
            mesure(nombre)
    else:
        essai()
        refus()
