"""Disposable loopback Station -> C caster -> real Hub QC, synthetic observations.
No VPN, hardware, remote download or production configuration is used.
"""
import os, pathlib, subprocess, tempfile, socket, time, json, urllib.request, hashlib
ROOT=pathlib.Path(__file__).resolve().parents[2]
BIN=pathlib.Path(os.environ['LOCAL_BIN'])
PG=pathlib.Path(os.environ['LOCAL_PG_BIN'])
OUT=pathlib.Path(os.environ['LOCAL_QC_REPORT'])
# Caster C23 de la copie épinglée caster/ (mission 48) : LOCAL_CASTER, sinon construit par scripts/caster-c23.sh.
CASTER=pathlib.Path(os.environ.get('LOCAL_CASTER') or subprocess.run([str(ROOT/'scripts/caster-c23.sh')],check=True,capture_output=True,text=True).stdout.strip())

def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1',0));return s.getsockname()[1]

ports=[port() for _ in range(5)]
assert len(set(ports))==5
pp,hp,cp,sp,closed=ports
procs=[];logs=[];checks=[]
report={'scope':'synthetic loopback Station/caster/Hub QC;not GNSS accuracy qualification','checks':checks,
        'binaries':{name:hashlib.sha256((BIN/name).read_bytes()).hexdigest() for name in ('backoffice','gnss-qc','gnss-sim','rtkc-station')}}
def check(name,ok):
    checks.append({'name':name,'pass':bool(ok)})
    assert ok,name

with tempfile.TemporaryDirectory(prefix='station-qc-local-') as tmp:
    w=pathlib.Path(tmp)
    env={'PATH':'/usr/bin:/bin','HOME':str(w),'LANG':'C.UTF-8','LD_LIBRARY_PATH':os.environ['LOCAL_PG_LIB']}
    def spawn(name,args,environment):
        log=(w/(name+'.log')).open('wb');logs.append(log)
        p=subprocess.Popen([str(x) for x in args],env=environment,cwd=w,stdout=log,stderr=subprocess.STDOUT)
        procs.append(p);return p
    try:
        subprocess.run([str(PG/'initdb'),'-D',str(w/'pg'),'--auth=trust','--no-locale','-E','UTF8'],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,check=True,timeout=30)
        spawn('pg',[PG/'postgres','-D',w/'pg','-h','127.0.0.1','-p',str(pp),'-k',w,'-c','jit=off'],env)
        for _ in range(100):
            if subprocess.run([str(PG/'pg_isready'),'-h','127.0.0.1','-p',str(pp)],env=env,stdout=subprocess.DEVNULL).returncode==0:break
            time.sleep(.1)
        else:raise RuntimeError('postgres readiness')
        user=subprocess.check_output(['id','-un'],text=True).strip()
        url=f'postgres://{user}@127.0.0.1:{pp}/postgres'
        henv={**env,'DATABASE_URL':url,'JWT_SECRET':'synthetic-fixture-not-for-production-000000000','ADMIN_PASSWORD':'local-only','MAPI_PASSWORD':'local-only','CASTER_HOST':'127.0.0.1','CASTER_PORT':str(cp),'CASTER_ADM_PORT':str(closed),'UPSTREAM_HOST':'127.0.0.1','UPSTREAM_PORT':str(closed),'HUB_BIND':f'127.0.0.1:{hp}','WG_ENABLE':'0','VBS_ENABLE':'0','SURVEY_DOWNLOAD':'0','ANTHROPIC_API_URL':f'http://127.0.0.1:{closed}','HUB_STATION_HTTP':'loopback','HUB_ARCHIVE_DAYS':'0'}
        for key,name in [('CASTER_CONFIG_DIR','generated'),('HUB_ARCHIVE_DIR','archive'),('HUB_DECIPEDE_DIR','decipede'),('HUB_UPDATES_DIR','updates'),('HUB_TLS_DIR','tls'),('SURVEY_DIR','survey'),('WG_DIR','wg'),('VBS_CONFIG_DIR','vbs')]:
            (w/name).mkdir();henv[key]=str(w/name)
        for name in ('header','blocklist'):(w/name).write_text('')
        henv.update(SOURCETABLE_HEADER=str(w/'header'),BLOCKLIST_BASE=str(w/'blocklist'))
        spawn('hub',[BIN/'backoffice'],henv)
        opener=urllib.request.build_opener(urllib.request.ProxyHandler({}))
        def request(path,body=None,token=None):
            headers={'Content-Type':'application/json'}
            if token:headers['Authorization']='Bearer '+token
            q=urllib.request.Request(f'http://127.0.0.1:{hp}/api/v1'+path,data=None if body is None else json.dumps(body).encode(),headers=headers)
            with opener.open(q,timeout=3) as r:return json.load(r)
        for _ in range(100):
            try:
                auth=request('/auth/login',{'username':'admin','password':'local-only'})['token'];break
            except (OSError,ValueError):time.sleep(.2)
        else:raise RuntimeError('hub readiness')
        request('/bases',{'mountpoint':'LOCALQC','lat':45.,'lon':3.},auth)
        subprocess.run([str(PG/'psql'),url,'-v','ON_ERROR_STOP=1','-c',"UPDATE bases SET qc_enabled=true WHERE mountpoint='LOCALQC'"],env=env,stdout=subprocess.DEVNULL,check=True,timeout=5)
        (w/'source.auth').write_text('SIMIN:SIMIN:local-only\nLOCALQC:LOCALQC:local-only\n')
        (w/'host.auth').write_text('');(w/'caster.block').write_text('127.0.0.1 -1\n')
        (w/'sourcetable').write_text(''.join(f'STR;{m};{m};RTCM 3;1074;0;GPS;LOCAL;FRA;45;3;0;0;TEST;none;N;N;0;\n' for m in ('SIMIN','LOCALQC'))+'ENDSOURCETABLE\n')
        (w/'caster.yaml').write_text(f'''listen:
  - port: {cp}
    ip: 127.0.0.1
    no_adm: true
host_auth_file: {w}/host.auth
source_auth_file: {w}/source.auth
blocklist_file: {w}/caster.block
sourcetable_file: {w}/sourcetable
access_log: {w}/access.log
log: {w}/caster.log
log_level: INFO
''')
        spawn('caster',[CASTER,'-c',w/'caster.yaml'],env)
        time.sleep(.3)
        spawn('sim',[BIN/'gnss-sim','source','127.0.0.1',str(cp),'SIMIN','local-only','45','3','0'],env)
        (w/'password').write_text('local-only');(w/'password').chmod(0o600)
        token=request('/bases/LOCALQC/station-tokens',{'scopes':['status:read']},auth)['token']
        (w/'hub-token').write_text(token);(w/'hub-token').chmod(0o600)
        (w/'station.toml').write_text(f'''[api]
listen = "127.0.0.1:{sp}"
[[pipeline]]
id = "qc"
[[pipeline.input]]
kind = "ntrip"
host = "127.0.0.1"
port = {cp}
mountpoint = "SIMIN"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {cp}
mountpoint = "LOCALQC"
user = "LOCALQC"
password_file = "password"
version = 2
[[hub]]
url = "http://127.0.0.1:{hp}"
token_file = "hub-token"
pipeline = "qc"
metadata = false
reports = false
events = false
update = false
''')
        spawn('station',[BIN/'rtkc-station','--config',w/'station.toml'],env)
        spawn('qc',[BIN/'gnss-qc'],henv)
        def rows():
            sql="SELECT coalesce(json_agg(q),'[]'::json) FROM (SELECT frames,epochs,crc_errors,has_1005,has_1033,score FROM stream_qc WHERE mountpoint='LOCALQC' AND frames>0 ORDER BY id DESC LIMIT 3) q"
            return json.loads(subprocess.check_output([str(PG/'psql'),url,'-At','-v','ON_ERROR_STOP=1','-c',sql],env=env,text=True,timeout=5))
        deadline=time.monotonic()+85
        while time.monotonic()<deadline:
            check_alive=all(p.poll() is None for p in procs)
            if not check_alive:raise RuntimeError('fixture child exited')
            values=rows()
            if len(values)>=2 and all(r['epochs']>0 and r['has_1005'] and r['has_1033'] and r['score']>=90 for r in values[:2]):break
            time.sleep(1)
        check('two_positive_qc_windows',len(values)>=2 and all(r['epochs']>0 and r['has_1005'] and r['has_1033'] and r['score']>=90 for r in values[:2]))
        check('no_crc_errors',all(r['crc_errors']==0 for r in values))
        base=request('/bases/LOCALQC',token=auth)
        check('hub_api_reports_positive_qc',base['health_score']>=90)
        deadline=time.monotonic()+185
        exchanges=[]
        while time.monotonic()<deadline:
            with opener.open(f'http://127.0.0.1:{sp}/api/hub/exchanges',timeout=3) as r:
                exchanges=json.load(r)['exchanges']
            if any(x.get('path')=='/api/v1/station/status' and x.get('status')==200 for x in exchanges):break
            time.sleep(1)
        report['station_exchanges']=[{k:x.get(k) for k in ('path','status','code','at_utc')} for x in exchanges]
        check('real_station_reads_positive_hub_status',any(x.get('path')=='/api/v1/station/status' and x.get('status')==200 for x in exchanges))
        check('exchange_diagnostics_hide_token',token not in json.dumps(exchanges))
        report['windows']=values;report['hub_health_score']=base['health_score'];report['pass']=True
    except Exception as error:
        report['pass']=False;report['error_type']=type(error).__name__
        # Only synthetic fixture logs, kept separately for diagnosis, not credentials in report.
        diag=OUT.with_suffix('.fixture.log')
        def safe_log(p):
            lines=p.read_text(errors='replace')[-5000:].splitlines()
            return '\n'.join(line for line in lines if 'action' not in line.lower()).replace(globals().get('token','never-match-fixture'), '***')
        diag.write_text('\n'.join('\n'+p.name+'\n'+safe_log(p) for p in w.glob('*.log')))
        raise
    finally:
        for p in reversed(procs):
            if p.poll() is None:
                p.terminate()
                try:p.wait(timeout=5)
                except subprocess.TimeoutExpired:p.kill();p.wait(timeout=5)
        for log in logs:log.close()
        OUT.write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
