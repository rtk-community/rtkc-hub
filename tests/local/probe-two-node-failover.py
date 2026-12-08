"""Two disposable PostgreSQL clusters and Hub processes, loopback only.

Fencing here kills only fixture-owned process groups. It is NOT physical fencing,
keepalived/VRRP validation, LAN failure testing or a deployment on two machines.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'deploy/failover'))
from controller import Controller
from state import StateStore

PG = Path(os.environ['PAIRING_PG_BIN'])
HUB = Path(os.environ['PAIRING_HUB_BINARY'])
OUT = Path(os.environ['FAILOVER_REPORT_FILE'])
env = {'PATH':str(PG)+':/usr/bin:/bin', 'HOME':'/tmp', 'LANG':'C.UTF-8',
       'LD_LIBRARY_PATH':os.environ.get('PAIRING_PG_LIB','')}
checks = []
report = {'scope':'two real PostgreSQL clusters and Hub binaries on PC loopback; process fencing only; no VRRP or hardware proof',
          'checks':checks,'hub_sha256':hashlib.sha256(HUB.read_bytes()).hexdigest()}


def check(name, condition):
    checks.append({'name':name,'pass':bool(condition)})
    if not condition:raise AssertionError(name)


def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1',0))
        return s.getsockname()[1]


def wait_for(fn, seconds=15):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        try:
            if fn():return True
        except (OSError, ValueError, subprocess.SubprocessError):pass
        time.sleep(.1)
    return False


with tempfile.TemporaryDirectory(prefix='hub-failover-proof-') as tmp:
    root=Path(tmp);processes=[];handles=[]
    ports={n:port() for n in ['pg_a','pg_b','hub_a','hub_b','closed']}
    user=subprocess.check_output(['id','-un'],text=True).strip()

    def cmd(args, timeout=25):
        try:
            return subprocess.run([str(a) for a in args],env=env,stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE,check=True,timeout=timeout)
        except subprocess.CalledProcessError as error:
            # All subprocess arguments and data belong to this disposable synthetic fixture.
            if Path(args[0]).name not in ('psql','pg_isready'):
                print(error.stderr.decode(errors='replace')[-2000:],flush=True)
            raise

    def sql(node, query):
        return cmd([PG/'psql','-X','-h','127.0.0.1','-p',ports['pg_'+node],'-d','postgres',
                    '-v','ON_ERROR_STOP=1','-Atqc',query],timeout=12).stdout.decode().strip()

    def spawn(args, name, extra=None):
        log=(root/(name+'.log')).open('wb');handles.append(log)
        p=subprocess.Popen([str(a) for a in args],env=extra or env,cwd=root,stdout=log,
                           stderr=subprocess.STDOUT,start_new_session=True)
        processes.append(p)
        return p

    def kill(p):
        if p.poll() is None:
            os.killpg(p.pid,signal.SIGKILL);p.wait(timeout=10)

    def start_pg(node):
        return spawn([PG/'postgres','-D',root/('db_'+node),'-h','127.0.0.1',
                      '-p',ports['pg_'+node],'-k',root,'-c','wal_log_hints=on',
                      '-c','synchronous_commit=remote_apply'], 'pg_'+node+'_'+str(len(processes)))

    def api(node,path,body=None,token=None):
        headers={'Content-Type':'application/json'}
        if token:headers['Authorization']='Bearer '+token
        req=urllib.request.Request(f"http://127.0.0.1:{ports['hub_'+node]}/api/v1{path}",
               headers=headers,data=None if body is None else json.dumps(body).encode())
        with urllib.request.urlopen(req,timeout=5) as r:return json.loads(r.read())

    def hub_env(node):
        work=root/('files_'+node);work.mkdir(exist_ok=True)
        e={**env,'DATABASE_URL':f"postgres://{user}@127.0.0.1:{ports['pg_'+node]}/postgres",
           'JWT_SECRET':'local-failover-fixture-not-for-production-0000000','ADMIN_PASSWORD':'local-fixture-password',
           'MAPI_PASSWORD':'local-fixture-mapi','CASTER_HOST':'127.0.0.1','CASTER_PORT':str(ports['closed']),
           'CASTER_ADM_PORT':str(ports['closed']),'UPSTREAM_HOST':'127.0.0.1','UPSTREAM_PORT':str(ports['closed']),
           'HUB_BIND':f"127.0.0.1:{ports['hub_'+node]}",'WG_ENABLE':'0','VBS_ENABLE':'0','SURVEY_DOWNLOAD':'0',
           'ANTHROPIC_API_URL':f"http://127.0.0.1:{ports['closed']}",'HUB_STATION_HTTP':'loopback'}
        for key,name in [('CASTER_CONFIG_DIR','caster'),('HUB_ARCHIVE_DIR','archive'),('HUB_DECIPEDE_DIR','decipede'),
                         ('HUB_UPDATES_DIR','updates'),('HUB_TLS_DIR','tls'),('SURVEY_DIR','survey'),('WG_DIR','wg'),('VBS_CONFIG_DIR','vbs')]:
            (work/name).mkdir(exist_ok=True);e[key]=str(work/name)
        for key,name in [('SOURCETABLE_HEADER','header'),('BLOCKLIST_BASE','blocklist')]:
            (work/name).write_text('');e[key]=str(work/name)
        return e

    def login(node):return api(node,'/auth/login',{'username':'admin','password':'local-fixture-password'})['token']

    try:
        cmd([PG/'initdb','-D',root/'db_a','--auth=trust','--no-locale','-E','UTF8','--data-checksums'])
        # Retain rewind WAL across the old primary's isolated crash recovery/checkpoint.
        with (root/'db_a/postgresql.conf').open('a') as f:
            # Extracted local PostgreSQL fixture does not ship the optional LLVM JIT runtime.
            f.write("\nwal_keep_size='128MB'\nwal_log_hints=on\njit=off\n")
        a=start_pg('a')
        check('primary_postgres_ready',wait_for(lambda:sql('a','SELECT 1')=='1'))
        ha=spawn([HUB],'hub_a',hub_env('a'))
        check('primary_hub_ready',wait_for(lambda:bool(login('a')),30))
        admin=login('a')
        api('a','/bases',{'mountpoint':'FAILOVER_PUBLIC_FIXTURE','lat':45.,'lon':3.},admin)
        cmd([PG/'pg_basebackup','-D',root/'db_b','-d',
             f"host=127.0.0.1 port={ports['pg_a']} user={user} application_name=node_b",'-R','-X','stream','--checkpoint=fast'],60)
        b=start_pg('b')
        check('standby_read_only',wait_for(lambda:sql('b','SELECT pg_is_in_recovery()')=='t'))
        sql('a',"ALTER SYSTEM SET synchronous_standby_names='FIRST 1 (node_b)'")
        sql('a','SELECT pg_reload_conf()')
        check('synchronous_remote_apply_ready',wait_for(lambda:sql('a',"SELECT count(*) FROM pg_stat_replication WHERE application_name='node_b' AND sync_state='sync'")=='1'))
        sql('a','CREATE TABLE failover_proof(id integer PRIMARY KEY, value text NOT NULL)')
        for i in range(20):sql('a',f"INSERT INTO failover_proof VALUES({i},'confirmed-{i}')")
        acknowledged=sql('a',"SELECT md5(string_agg(id::text||':'||value,',' ORDER BY id)) FROM failover_proof")
        check('acknowledged_transactions_replayed_before_failure',sql('b',"SELECT md5(string_agg(id::text||':'||value,',' ORDER BY id)) FROM failover_proof")==acknowledged)
        # Copy only this fixture's files. The production synchronization adapter is not tested here.
        shutil.copytree(root/'files_a',root/'files_b',dirs_exist_ok=True)
        class LocalAdapter:
            hb=None
            published=False
            def fence(self,peer,nonce):
                kill(ha);kill(a)
                return {'peer':peer,'nonce':nonce,'isolated':ha.poll() is not None and a.poll() is not None}
            def verify_fence(self,peer,nonce):return ha.poll() is not None and a.poll() is not None
            def promote_database(self):cmd([PG/'pg_ctl','-D',root/'db_b','-w','-t','10','promote'])
            def database_is_primary(self):return sql('b','SELECT NOT pg_is_in_recovery()')=='t'
            def start_services(self):self.hb=spawn([HUB],'hub_b',hub_env('b'))
            def services_healthy(self):return wait_for(lambda:bool(login('b')),20)
            def publish_address(self):self.published=True # logical authority only, no real virtual IP
            def withdraw_address(self):self.published=False
            def stop_services(self):
                if self.hb:kill(self.hb)
        state_path=root/'state_b';state_path.mkdir(mode=0o700)
        io=LocalAdapter()
        with StateStore(state_path) as state:
            state.save(dict(schema=1,node='b',peer='a',role='standby',generation=0,events=[]))
            controller=Controller('b','a',state,io,time.monotonic)
            observation=dict(gateway_ok=True,local_healthy=True,peer_healthy=False,local_recovery=True,
                             wal_replay_complete=True,synchronous_history=True,private_files_match=True)
            failure=time.monotonic();kill(ha);kill(a)
            # Real 30-second continuous monitoring window, no accelerated clock.
            for _ in range(7):
                controller.tick(observation)
                if io.published:break
                time.sleep(5)
            report['failure_to_hub_ready_seconds']=time.monotonic()-failure
            check('replacement_hub_ready_under_60_seconds',io.published and report['failure_to_hub_ready_seconds']<60)
            check('all_pre_failure_acknowledgements_preserved',sql('b',"SELECT md5(string_agg(id::text||':'||value,',' ORDER BY id)) FROM failover_proof")==acknowledged)
            check('synthetic_base_preserved',sql('b',"SELECT count(*) FROM bases WHERE mountpoint='FAILOVER_PUBLIC_FIXTURE'")=='1')
            check('promoted_primary_accepts_new_transaction',sql('b',"INSERT INTO failover_proof VALUES(20,'after-promotion') RETURNING id")=='20')
            check('old_hub_and_database_remain_dead',ha.poll() is not None and a.poll() is not None)
        # Crash recovery only over private Unix socket; old Hub never starts.
        recovered=spawn([PG/'postgres','-D',root/'db_a','-h','','-p',ports['pg_a'],'-k',root,
                         '-c','synchronous_standby_names='],'old_pg_isolated_recovery')
        check('old_primary_recovered_without_network',wait_for(lambda:cmd([PG/'pg_isready','-h',root,'-p',ports['pg_a']]).returncode==0))
        cmd([PG/'pg_ctl','-D',root/'db_a','-m','fast','-w','stop']);recovered.wait(timeout=10)
        cmd([PG/'pg_rewind','--target-pgdata',root/'db_a','--source-server',
             f"host=127.0.0.1 port={ports['pg_b']} user={user} dbname=postgres application_name=node_a",'-R'],60)
        anew=start_pg('a')
        check('old_primary_rejoins_readonly',wait_for(lambda:sql('a','SELECT pg_is_in_recovery()')=='t'))
        check('rejoined_standby_has_post_promotion_transaction',wait_for(lambda:sql('a','SELECT count(*) FROM failover_proof')=='21'))
        sql('b',"ALTER SYSTEM SET synchronous_standby_names='FIRST 1 (node_a)'");sql('b','SELECT pg_reload_conf()')
        check('synchronous_protection_restored',wait_for(lambda:sql('b',"SELECT count(*) FROM pg_stat_replication WHERE application_name='node_a' AND sync_state='sync'")=='1'))
        check('no_automatic_hub_failback',ha.poll() is not None and io.hb.poll() is None)
        report['result']='PASS'
    except BaseException as error:
        report['result']='FAIL'
        report['failure_type']=type(error).__name__
        raise
    finally:
        for p in reversed(processes):kill(p)
        for handle in handles:handle.close()
        OUT.write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({'result':report.get('result','FAIL'),'checks':len(checks),'seconds':report.get('failure_to_hub_ready_seconds')}))
