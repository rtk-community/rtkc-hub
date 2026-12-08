import os, subprocess, tempfile, pathlib, socket, time, json, urllib.request, urllib.error, hashlib
ROOT=pathlib.Path(__file__).resolve().parents[2]
OUT=pathlib.Path(os.environ['PAIRING_REPORT_FILE'])
PG=pathlib.Path(os.environ['PAIRING_PG_BIN'])
HUB=pathlib.Path(os.environ['PAIRING_HUB_BINARY'])
checks=[]
def port():
 with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
def check(name,ok):
 checks.append({'name':name,'pass':bool(ok)})
 assert ok,name
pgport,hport,closed,tlsport=port(),port(),port(),port()
env={'PATH':'/usr/bin:/bin','HOME':'/tmp','LANG':'C.UTF-8','LD_LIBRARY_PATH':os.environ.get('PAIRING_PG_LIB', '')}
pg=None;hub=None;station=None
result={'scope':'Local Hub redundancy report API and hubctl; disposable PostgreSQL and simulated controller','checks':checks,'hub_sha256':hashlib.sha256(HUB.read_bytes()).hexdigest()}
with tempfile.TemporaryDirectory(prefix='station-contract-probe-') as tmp:
 w=pathlib.Path(tmp)
 try:
  subprocess.run([str(PG/'initdb'),'-D',str(w/'data'),'--auth=trust','--no-locale','-E','UTF8'],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,check=True,timeout=30)
  pglog=(w/'pg.log').open('wb');hublog=(w/'hub.log').open('wb')
  pg=subprocess.Popen([str(PG/'postgres'),'-D',str(w/'data'),'-h','127.0.0.1','-p',str(pgport),'-k',str(w)],env=env,stdout=pglog,stderr=subprocess.STDOUT)
  for _ in range(50):
   ready=subprocess.run([str(PG/'pg_isready'),'-h','127.0.0.1','-p',str(pgport)],env=env,stdout=subprocess.DEVNULL).returncode==0
   if ready:break
   time.sleep(.1)
  check('isolated_postgresql_ready',ready)
  user=subprocess.check_output(['id','-un'],text=True).strip()
  url=f'postgres://{user}@127.0.0.1:{pgport}/postgres'
  henv={**env,'DATABASE_URL':url,'JWT_SECRET':'local-fixture-jwt-not-for-production-000000000','ADMIN_PASSWORD':'local-fixture-password','MAPI_PASSWORD':'local-fixture-mapi','CASTER_HOST':'127.0.0.1','CASTER_PORT':str(closed),'CASTER_ADM_PORT':str(closed),'UPSTREAM_HOST':'127.0.0.1','UPSTREAM_PORT':str(closed),'HUB_BIND':f'127.0.0.1:{hport}','WG_ENABLE':'0','VBS_ENABLE':'0','SURVEY_DOWNLOAD':'0','ANTHROPIC_API_URL':f'http://127.0.0.1:{closed}','HUB_STATION_HTTP':'loopback','HUB_TLS_BIND':f'127.0.0.1:{tlsport}','HUB_TLS_SANS':'127.0.0.1'}
  for key,name in [('CASTER_CONFIG_DIR','caster'),('HUB_ARCHIVE_DIR','archive'),('HUB_DECIPEDE_DIR','decipede'),('HUB_UPDATES_DIR','updates'),('HUB_TLS_DIR','tls'),('SURVEY_DIR','survey'),('WG_DIR','wg'),('VBS_CONFIG_DIR','vbs')]:
   (w/name).mkdir();henv[key]=str(w/name)
  (w/'header').write_text('');(w/'blocklist').write_text('')
  henv.update(SOURCETABLE_HEADER=str(w/'header'),BLOCKLIST_BASE=str(w/'blocklist'))
  report_dir=w/'report';report_dir.mkdir(mode=0o700)
  henv['FAILOVER_STATUS_FILE']=str(report_dir/'state.json')
  hub=subprocess.Popen([str(HUB)],env=henv,cwd=w,stdout=hublog,stderr=subprocess.STDOUT)
  def request(path,token=None,body=None,method=None):
   headers={'Content-Type':'application/json'}
   if token:headers['Authorization']='Bearer '+token
   req=urllib.request.Request(f'http://127.0.0.1:{hport}/api/v1'+path,data=None if body is None else json.dumps(body).encode(),headers=headers,method=method)
   try:
    with urllib.request.urlopen(req,timeout=5) as r:return r.status,json.loads(r.read())
   except urllib.error.HTTPError as e:return e.code,json.loads(e.read())
  for _ in range(100):
   try:
    status,data=request('/auth/login',body={'username':'admin','password':'local-fixture-password'})
    if status==200:break
   except (OSError,ValueError):pass
   if hub.poll() is not None:raise RuntimeError('hub exited before readiness')
   time.sleep(.2)
  check('admin_login',status==200 and bool(data.get('token')))
  admin=data['token']
  import sys
  sys.path.insert(0,str(ROOT/'deploy/failover'))
  from reporting import Reporter
  from controller import Controller
  from test_controller import Store,Adapter
  ctl=HUB.with_name('hubctl')
  status,data=request('/host/redundancy')
  check('anonymous_denied',status==401)
  status,data=request('/host/redundancy',admin)
  check('missing_report_unavailable',status==200 and data['state']=='unavailable' and data['report'] is None)
  controller=Controller('b','a',Store(),Adapter(),lambda:0)
  with Reporter(report_dir) as reporter:
   reporter.publish(controller,dict(peer_healthy=True,replication_lag_seconds=.25,secret='DO_NOT_EXPORT'))
   status,data=request('/host/redundancy',admin)
   check('real_writer_to_api',status==200 and data['state']=='recent' and data['report']['hub']['role']=='standby')
   check('no_control_or_secrets',not data['control_available'] and 'DO_NOT_EXPORT' not in json.dumps(data))
   cli=json.loads(subprocess.check_output([str(ctl),'failover-status'],env={**env,'FAILOVER_STATUS_FILE':str(report_dir/'state.json')},timeout=5))
   check('cli_without_database_configuration',cli['state']=='recent' and cli['report']==data['report'])
   controller.poisoned=True;reporter.publish(controller,{})
   status,data=request('/host/redundancy',admin)
   check('revoked_authority_shown_blocked',data['report']['hub']['role']=='blocked' and data['report']['hub']['authority_revoked'])
   reporter.clock=lambda:time.time()-16;reporter.publish(controller,{})
   status,data=request('/host/redundancy',admin)
   check('stale_roles_hidden',data['state']=='stale' and data['report'] is None)
  (report_dir/'state.json').write_text('{"password":"DO_NOT_EXPORT"}')
  status,data=request('/host/redundancy',admin)
  check('foreign_report_refused_without_disclosure',data['state']=='invalid' and 'DO_NOT_EXPORT' not in json.dumps(data))
  sql="INSERT INTO users(username,password_hash,role) SELECT 'owner-test',password_hash,'owner' FROM users WHERE username='admin'"
  subprocess.run([str(PG/'psql'),url,'-v','ON_ERROR_STOP=1','-c',sql],env=env,stdout=subprocess.DEVNULL,check=True,timeout=5)
  status,data=request('/auth/login',body={'username':'owner-test','password':'local-fixture-password'})
  check('owner_fixture_login',status==200)
  status,data=request('/host/redundancy',data['token'])
  check('owner_denied',status==403)
  request_object=urllib.request.Request(f'http://127.0.0.1:{hport}/api/v1/host/redundancy',headers={'Authorization':'Bearer '+admin})
  with urllib.request.urlopen(request_object,timeout=5) as response:
   check('response_not_cached',response.headers.get('Cache-Control')=='no-store')
  result['result']='PASS'
 finally:
  for p in (station,hub,pg):
   if p is not None and p.poll() is None:
    p.terminate()
    try:p.wait(timeout=5)
    except subprocess.TimeoutExpired:p.kill();p.wait(timeout=5)
OUT.write_text(json.dumps(result,indent=2)+'\n')
print('PASS',len(checks),'local redundancy checks')
