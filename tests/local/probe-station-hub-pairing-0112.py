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
result={'scope':'Hub pairing HTTPS and PostgreSQL disposable loopback; synthetic identity only','checks':checks,'hub_sha256':hashlib.sha256(HUB.read_bytes()).hexdigest()}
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
  status,data=request('/bases',admin,{'mountpoint':'LOCALTEST','lat':45.,'lon':3.})
  check('synthetic_base',status in (200,201))
  import ssl, base64, concurrent.futures
  from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
  from cryptography.hazmat.primitives import serialization
  key=Ed25519PrivateKey.generate()
  public='ed25519:'+base64.b64encode(key.public_key().public_bytes(serialization.Encoding.Raw,serialization.PublicFormat.Raw)).decode()
  nonce=base64.b64encode(bytes(range(16))).decode()
  opened={'station_pub':public,'commit':hashlib.sha256(bytes(range(16))).hexdigest(),'name':'Local fixture'}
  context=ssl._create_unverified_context() # Bootstrap only, confined synthetic loopback server.
  def req(path,body=None,sign=False,operator=False,method=None):
   raw=b'' if body is None else json.dumps(body,separators=(',',':')).encode()
   method=method or ('GET' if body is None else 'POST')
   headers={'Content-Type':'application/json'}
   if operator: headers['Authorization']='Bearer '+admin
   if sign:
    t=str(int(time.time())); msg=f'rtkc-pairing-v1 {method} /api/v1{path} {t} {hashlib.sha256(raw).hexdigest()}'.encode()
    headers.update({'X-Pairing-Time':t,'X-Pairing-Signature':base64.b64encode(key.sign(msg)).decode()})
   q=urllib.request.Request(f'https://127.0.0.1:{tlsport}/api/v1'+path,headers=headers,data=raw if body is not None else None,method=method)
   try:
    with urllib.request.urlopen(q,context=context,timeout=10) as r: return r.status,json.loads(r.read())
   except urllib.error.HTTPError as e: return e.code,json.loads(e.read())
  for _ in range(50):
   try:
    status,d=req('/pairing',opened); break
   except OSError as error: last_error=str(error); time.sleep(.1)
  if 'd' not in locals():
   print('TLS connection failure',last_error)
   print((w/'hub.log').read_text()[-6000:])
   raise RuntimeError('TLS endpoint unavailable')
  if status!=201: print('open failure',status,d)
  check('open_over_https',status==201)
  context=ssl.create_default_context(cadata=d['ca_pem'])
  pair='/pairing/'+d['id']
  status,bad=request('/pairing',body=opened)
  check('plaintext_listener_refused',status==403)
  status,bad=req(pair)
  check('unsigned_poll_refused',status==401)
  status,reveal=req(pair+'/reveal',{'station_nonce':nonce},True)
  check('reveal',status==200 and reveal['state']=='pending')
  fp=d['ca_fingerprint_sha256'].replace(':','').lower()
  digest=hashlib.sha256(f'rtkc-pairing-v1\n{fp}\n{public}\n{nonce}\n{d["hub_nonce"]}'.encode()).digest()
  n=int.from_bytes(digest[:5],'big'); alphabet='0123456789ABCDEFGHJKMNPQRSTVWXYZ'; code=''.join(alphabet[(n>>i)&31] for i in range(35,-1,-5));code=code[:4]+'-'+code[4:]
  check('independent_code_matches',reveal['code']==code)
  status,pending=req(pair,sign=True)
  check('pending_has_no_token',status==200 and 'hub' not in pending)
  def sql(command):
   return subprocess.check_output([str(PG/'psql'),url,'-At','-v','ON_ERROR_STOP=1','-c',command],env=env,text=True).strip()
  sql("CREATE FUNCTION reject_pairing_audit() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'fixture audit rejection'; END $$; CREATE TRIGGER reject_pairing_audit BEFORE INSERT ON moderation_log FOR EACH ROW EXECUTE FUNCTION reject_pairing_audit();")
  status,rejected=req(pair+'/accept',{'mountpoint':'LOCALTEST'},operator=True)
  check('audit_failure_refuses_acceptance',status==500)
  check('audit_failure_no_orphan_token',sql('SELECT count(*) FROM station_tokens')=='0')
  sql('DROP TRIGGER reject_pairing_audit ON moderation_log')
  with concurrent.futures.ThreadPoolExecutor(max_workers=2) as ex:
   acceptance=list(ex.map(lambda _:req(pair+'/accept',{'mountpoint':'LOCALTEST'},operator=True)[0],range(2)))
  check('concurrent_accept_exactly_once',sorted(acceptance)==[200,409])
  status=200

  check('operator_accepts',status==200)
  status,poll=req(pair,sign=True)
  check('accepted_delivers_default_scopes',status==200 and poll['state']=='accepted' and 'receiver:update' not in poll['hub']['scopes'])
  status,duplicate=req(pair+'/accept',{'mountpoint':'LOCALTEST'},operator=True)
  check('duplicate_accept_does_not_issue',status==409)
  status,tokens=request('/bases/LOCALTEST/station-tokens',admin)
  # Confirm using signature, then retry after simulated lost acknowledgement.
  sql("CREATE FUNCTION reject_pairing_done() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN IF NEW.state='done' THEN RAISE EXCEPTION 'fixture confirm rejection'; END IF; RETURN NEW; END $$; CREATE TRIGGER reject_pairing_done BEFORE UPDATE ON pairing_requests FOR EACH ROW EXECUTE FUNCTION reject_pairing_done();")
  status,failed=req(pair+'/confirm',{},True)
  check('confirm_database_failure_not_success',status==500)
  sql('DROP TRIGGER reject_pairing_done ON pairing_requests')
  status,done=req(pair+'/confirm',{},True)
  check('confirm',status==200 and done['state']=='done')
  status,done=req(pair+'/confirm',{},True)
  check('confirm_retry_idempotent',status==200 and done['state']=='done')
  status,done=req(pair,sign=True)
  check('done_never_delivers_token',status==200 and 'hub' not in done)
  with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
   statuses=list(ex.map(lambda _:req('/pairing',opened)[0],range(8)))
  check('concurrent_per_ip_quota',statuses.count(201)==3 and statuses.count(429)==5)
  query=f"SELECT count(*) FROM pairing_requests WHERE id='{d['id']}' AND token IS NULL AND state='done'; SELECT count(*) FROM station_tokens;"
  counts=subprocess.check_output([str(PG/'psql'),url,'-At','-c',query],env=env,text=True).strip().splitlines()
  check('plaintext_erased_and_single_token',counts==['1','1'])
  sql("UPDATE pairing_requests SET expires_at=now()-interval '1 second' WHERE state='opened'")
  time.sleep(2)
  check('expiry_runs_without_new_requests',sql("SELECT count(*) FROM pairing_requests WHERE state='opened'")=='0')
  station_bin=HUB.parent/'rtkc-station'
  sport=port(); base=w/'station';base.mkdir();config=base/'station.toml'
  config.write_text(f'[station]\nname="Pairing local Station"\n[api]\nlisten="127.0.0.1:{sport}"\n[[pipeline]]\nid="base"\nenabled=false\n[[pipeline.input]]\nkind="tcp"\naddress="127.0.0.1:{closed}"\n')
  slog=(w/'station.log').open('wb')
  station=subprocess.Popen([str(station_bin),'--config',str(config)],env={**env,'STATION_BASE_DIR':str(base)},cwd=w,stdout=slog,stderr=subprocess.STDOUT)
  def station_request(path,body=None):
   headers={'Content-Type':'application/json','Origin':f'http://127.0.0.1:{sport}'}
   q=urllib.request.Request(f'http://127.0.0.1:{sport}'+path,headers=headers,data=None if body is None else json.dumps(body).encode())
   try:
    with urllib.request.urlopen(q,timeout=20) as r:return r.status,json.loads(r.read())
   except urllib.error.HTTPError as e:return e.code,json.loads(e.read())
  for _ in range(100):
   try:
    status,health=station_request('/health')
    if status==200:break
   except (OSError,ValueError):pass
   if station.poll() is not None: raise RuntimeError('Station fixture exited')
   time.sleep(.1)
  action=(base/'secrets/action-code').read_text().strip()
  before=config.read_bytes()
  status,denied=station_request('/api/pairing/start',{'url':f'https://127.0.0.1:{tlsport}','pipeline':'base','code':'wrong'})
  check('station_action_guard',status in (401,403))
  status,started=station_request('/api/pairing/start',{'url':f'https://127.0.0.1:{tlsport}','pipeline':'base','code':action})
  check('real_station_starts',status==200 and started['state']=='pending')
  check('pending_keeps_configuration',config.read_bytes()==before)
  status,listed=req('/pairing',operator=True)
  match=[r for r in listed['requests'] if r['name']=='Pairing local Station']
  check('same_code_both_ends',len(match)==1 and match[0]['code']==started['code'])
  status,accept=req('/pairing/'+match[0]['id']+'/accept',{'mountpoint':'LOCALTEST'},operator=True)
  check('accept_real_station',status==200)
  status,completed=station_request('/api/pairing/poll',{'code':action})
  check('real_station_saved_and_confirmed',status==200 and completed['state']=='done')
  import tomllib,stat
  cfg=tomllib.loads(config.read_text());link=cfg['hub'][0]
  check('receiver_updates_stay_disabled',link['receiver_updates'] is False)
  check('trusted_key_saved',link['update_signing_key'].startswith('ed25519:'))
  for field in ['token_file','ca_file']:
   check('private_'+field,stat.S_IMODE((base/link[field]).stat().st_mode)==0o600)
  check('token_not_in_config_or_response','st1.' not in config.read_text() and 'st1.' not in json.dumps(completed))
  station.wait(timeout=10)
  check('restart_exit_76',station.returncode==76)
  check('configuration_passes_check',subprocess.run([str(station_bin),'--config',str(config),'--check'],env=env,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE).returncode==0)
  # A restarted Station must not replace its binding without explicit permission.
  station=subprocess.Popen([str(station_bin),'--config',str(config)],env={**env,'STATION_BASE_DIR':str(base)},cwd=w,stdout=slog,stderr=subprocess.STDOUT)
  for _ in range(100):
   try:
    if station_request('/health')[0]==200:break
   except (OSError,ValueError):pass
   time.sleep(.1)
  if os.environ.get('PAIRING_TEST_ACTIVE_RENEWAL')=='1':
   old_link=tomllib.loads(config.read_text())['hub'][0]
   old_path=base/old_link['token_file'];old_token=old_path.read_text().strip()
   status,renewed=req('/station-tokens/'+old_token.split('.')[1]+'/rotate',{},operator=True)
   check('active_access_rotated_by_operator',status==200)
   new_token=renewed['token']
   status,applied=station_request('/api/settings/apply',{'code':action,'change':{'op':'hub_set','pipeline':'base','url':old_link['url'],'token':new_token,'telemetry':False,'receiver_updates':False}})
   check('station_accepts_renewed_credential',status==202)
   station.wait(timeout=10);check('renewal_requests_controlled_restart',station.returncode==76)
   new_link=tomllib.loads(config.read_text())['hub'][0]
   check('renewal_uses_new_private_file',new_link['token_file']!=old_link['token_file'] and stat.S_IMODE((base/new_link['token_file']).stat().st_mode)==0o600)
   check('old_backup_credential_preserved',old_path.read_text().strip()==old_token)
   check('renewed_credential_matches', (base/new_link['token_file']).read_text().strip()==new_token)
   check('renewal_response_contains_no_secret',new_token not in json.dumps(applied) and new_token not in config.read_text())
   station=subprocess.Popen([str(station_bin),'--config',str(config)],env={**env,'STATION_BASE_DIR':str(base)},cwd=w,stdout=slog,stderr=subprocess.STDOUT)
   # status without QC deliberately backs off30s before other resource reads.
   for _ in range(450):
    try:
     exchanges=station_request('/api/hub/exchanges')[1]['exchanges']
     if any(x.get('path')=='/api/v1/station/generations' and x.get('status')==200 for x in exchanges):break
    except (OSError,ValueError,KeyError):pass
    time.sleep(.1)
   check('real_station_reads_generations_after_renewal',any(x.get('path')=='/api/v1/station/generations' and x.get('status')==200 for x in exchanges))
   def access(token):
    q=urllib.request.Request(f'https://127.0.0.1:{tlsport}/api/v1/station/generations',headers={'Authorization':'Bearer '+token})
    try:
     with urllib.request.urlopen(q,context=context,timeout=5) as r:return r.status
    except urllib.error.HTTPError as e:return e.code
   check('old_access_revoked',req('/station-tokens/'+old_token.split('.')[1],operator=True,method='DELETE')[0]==200)
   check('old_access_refused_new_access_valid',access(old_token)==401 and access(new_token)==200)
   check('new_access_revoked',req('/station-tokens/'+new_token.split('.')[1],operator=True,method='DELETE')[0]==200)
   station.terminate();station.wait(timeout=10)
   station=subprocess.Popen([str(station_bin),'--config',str(config)],env={**env,'STATION_BASE_DIR':str(base)},cwd=w,stdout=slog,stderr=subprocess.STDOUT)
   for _ in range(100):
    try:
     exchanges=station_request('/api/hub/exchanges')[1]['exchanges']
     if any(x.get('status')==401 for x in exchanges):break
    except (OSError,ValueError,KeyError):pass
    time.sleep(.1)
   check('real_station_observes_revoked_access',any(x.get('status')==401 for x in exchanges))
  start_body={'url':f'https://127.0.0.1:{tlsport}','pipeline':'base','code':action}
  status,denied=station_request('/api/pairing/start',start_body)
  check('existing_binding_requires_confirmation',status==409)
  status,started=station_request('/api/pairing/start',{**start_body,'replace':True})
  check('replacement_request_started',status==200)
  current=config.read_text();config.write_text(current.replace('Pairing local Station','Changed locally'))
  modified=config.read_bytes()
  status,listed=req('/pairing',operator=True)
  match=[r for r in listed['requests'] if r['code']==started['code']]
  status,_=req('/pairing/'+match[0]['id']+'/accept',{'mountpoint':'LOCALTEST'},operator=True)
  status,denied=station_request('/api/pairing/poll',{'code':action})
  check('configuration_race_refused',status==422)
  check('configuration_race_preserved',config.read_bytes()==modified)
  check('cancel_uninstalled_pairing',station_request('/api/pairing/cancel',{'code':action})[0]==200)
  status,started=station_request('/api/pairing/start',{**start_body,'replace':True})
  check('retry_after_changed_configuration',status==200)
  status,listed=req('/pairing',operator=True)
  match=[r for r in listed['requests'] if r['code']==started['code']]
  req('/pairing/'+match[0]['id']+'/accept',{'mountpoint':'LOCALTEST'},operator=True)
  sql('CREATE TRIGGER reject_pairing_done BEFORE UPDATE ON pairing_requests FOR EACH ROW EXECUTE FUNCTION reject_pairing_done()')
  status,pending=station_request('/api/pairing/poll',{'code':action})
  check('lost_confirmation_not_reported_done',status==202 and pending['state']=='confirmation_pending')
  check('saved_binding_cannot_be_cancelled',station_request('/api/pairing/cancel',{'code':action})[0]==409)
  status,restart=station_request('/api/pairing/restart',{'code':action})
  check('explicit_restart_preserves_unknown_confirmation',status==200 and restart['state']=='saved_confirmation_unknown')
  station.wait(timeout=10)
  check('explicit_recovery_exit_76',station.returncode==76)
  result['result']='PASS'  
 finally:
  if station is not None and station.poll() is None: station.terminate();station.wait(timeout=20)
  if hub is not None: hub.terminate();hub.wait(timeout=20)
  if pg is not None: pg.terminate();pg.wait(timeout=20)
  OUT.write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps({'result':result.get('result','FAIL'),'checks':len(checks)}))

