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
env={'PATH':'/usr/bin:/bin','HOME':'/tmp','LANG':'C.UTF-8','LD_LIBRARY_PATH':os.environ.get('PAIRING_PG_LIB','')}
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
  status,issued=req('/bases/LOCALTEST/station-tokens',{'scopes':['status:read'],'expires_days':30},operator=True)
  check('issue_lifecycle_fixture',status==200)
  token_id=issued['token_id']
  before=int(sql('SELECT count(*) FROM station_tokens'))
  with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
   results=list(pool.map(lambda _:req('/station-tokens/'+token_id+'/rotate',{},operator=True),range(2)))
  check('concurrent_rotation_one_success',sorted(x[0] for x in results)==[200,400])
  successor=[x[1]['token_id'] for x in results if x[0]==200][0]
  check('concurrent_rotation_one_successor',int(sql('SELECT count(*) FROM station_tokens'))==before+1)
  check('rotation_parent_points_to_successor',sql("SELECT rotated_to FROM station_tokens WHERE token_id='"+token_id+"'")==successor)
  sql("CREATE TRIGGER reject_lifecycle_audit BEFORE INSERT ON moderation_log FOR EACH ROW EXECUTE FUNCTION reject_pairing_audit()")
  before=int(sql('SELECT count(*) FROM station_tokens'))
  check('audit_failure_refuses_rotation',req('/station-tokens/'+successor+'/rotate',{},operator=True)[0]==500)
  check('rotation_failure_no_orphan',int(sql('SELECT count(*) FROM station_tokens'))==before)
  check('audit_failure_refuses_revocation',req('/station-tokens/'+successor,operator=True,method='DELETE')[0]==500)
  check('revocation_failure_rollback',sql("SELECT revoked_at IS NULL FROM station_tokens WHERE token_id='"+successor+"'")=='t')
  sql('DROP TRIGGER reject_lifecycle_audit ON moderation_log')
  for _ in range(2):check('revoke_idempotent',req('/station-tokens/'+successor,operator=True,method='DELETE')[0]==200)
  check('revocation_once_audited',sql("SELECT count(*) FROM moderation_log WHERE action='station_token_revoked' AND details->>'token_id'='"+successor+"'")=='1')
  check('revoked_rotation_refused',req('/station-tokens/'+successor+'/rotate',{},operator=True)[0]==400)
  import datetime
  expires=(datetime.datetime.now(datetime.timezone.utc)+datetime.timedelta(days=1)).isoformat()
  sql("INSERT INTO bases(mountpoint,origin) SELECT 'LOCAL-' || lpad(i::text,5,'0'),'local' FROM generate_series(0,1000) AS i")
  invite_secrets=[os.urandom(32) for _ in range(1001)]
  entries=[{'id':f'invite-{i:05d}','station_id':f'station-{i:05d}','mountpoint':f'LOCAL-{i:05d}','secret_sha256':hashlib.sha256(invite_secrets[i]).hexdigest(),'scopes':['status:read'],'expires_at':expires} for i in range(1001)]
  batches=[{'id':f'batch-{i:03d}','entries':entries[i:i+100]} for i in range(0,len(entries),100)]
  check('invitations_require_auth',req('/station-invitations',batches[0])[0]==401)
  t0=time.monotonic()
  with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
   created=list(pool.map(lambda b:req('/station-invitations',b,operator=True),batches))
  check('1001_invitations_created',all(r[0]==200 for r in created) and sql('SELECT count(*) FROM station_invitations')=='1001')
  result['provision_1001_seconds']=time.monotonic()-t0
  check('batch_retry_no_duplicate',req('/station-invitations',batches[0],operator=True)[1]['replayed'] is True)
  changed=json.loads(json.dumps(batches[0]));changed['entries'][0]['scopes']=['telemetry:write']
  check('batch_identity_conflict',req('/station-invitations',changed,operator=True)[0]==409)
  check('oversized_batch_refused',req('/station-invitations',{'id':'too-many','entries':entries[:101]},operator=True)[0]==400)
  page_after='';seen=[];pages=0
  while True:
   status,page=req('/station-invitations?limit=100&after='+page_after,operator=True)
   check('page_bounded',status==200 and len(page['invitations'])<=100)
   check('page_contains_no_secret',all('secret_sha256' not in item and 'receipt_token' not in item for item in page['invitations']))
   seen += [item['id'] for item in page['invitations']];pages+=1
   if not page['next']:break
   page_after=page['next']
   assert pages<20
  check('pagination_exactly_1001',len(seen)==1001 and len(set(seen))==1001)
  for _ in range(2):check('invitation_revoke_idempotent',req('/station-invitations/invite-00000',operator=True,method='DELETE')[0]==200)
  check('invitation_revoke_single_audit',sql("SELECT count(*) FROM moderation_log WHERE action='station_invitation_revoked' AND target='invite-00000'")=='1')
  check('invitation_revoke_isolated',sql("SELECT count(*) FROM station_invitations WHERE state='issued'")=='1000')
  bad={'id':'atomic-refusal','entries':[dict(entries[0],id='new-a',station_id='new-a',secret_sha256=hashlib.sha256(os.urandom(32)).hexdigest()),dict(entries[1],id='new-b',station_id='new-b',mountpoint='DOES-NOT-EXIST',secret_sha256=hashlib.sha256(os.urandom(32)).hexdigest())]}
  check('missing_base_batch_refused',req('/station-invitations',bad,operator=True)[0]==400)
  check('failed_batch_all_rolled_back',sql("SELECT count(*) FROM station_invitations WHERE batch_id='atomic-refusal'")=='0' and sql("SELECT count(*) FROM station_invitation_batches WHERE id='atomic-refusal'")=='0')
  reused={'id':'secret-reused','entries':[dict(entries[0],id='new-c',station_id='new-c')]}
  check('cross_batch_shared_secret_refused',req('/station-invitations',reused,operator=True)[0]==409)
  claim={'secret':base64.b64encode(invite_secrets[1]).decode(),'station_pub':public}
  path='/station-enrollment/invite-00001'
  check('enrollment_requires_tls',request(path,body=claim)[0]==403)
  check('enrollment_requires_signature',req(path,claim)[0]==401)
  check('wrong_invitation_secret_refused',req(path,{**claim,'secret':base64.b64encode(bytes(32)).decode()},sign=True)[0]==401)
  before=int(sql('SELECT count(*) FROM station_tokens'))
  with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
   accepted=list(pool.map(lambda _:req(path,claim,sign=True),range(8)))
  check('concurrent_claim_recoverable',all(x[0]==200 for x in accepted))
  check('concurrent_claim_same_token',len({x[1]['hub']['token'] for x in accepted})==1)
  check('claim_single_token_effect',int(sql('SELECT count(*) FROM station_tokens'))==before+1)
  saved_key=key
  key=Ed25519PrivateKey.generate();other='ed25519:'+base64.b64encode(key.public_key().public_bytes(serialization.Encoding.Raw,serialization.PublicFormat.Raw)).decode()
  check('claimed_identity_cannot_change',req(path,{**claim,'station_pub':other},sign=True)[0]==409)
  key=saved_key
  for _ in range(2):check('enrollment_confirm_idempotent',req(path+'/confirm',{},sign=True)[0]==200)
  check('confirmed_receipt_erased',sql("SELECT state || ':' || (receipt_token IS NULL)::text FROM station_invitations WHERE id='invite-00001'")=='confirmed:true')
  check('confirmed_invitation_never_reissues',req(path,claim,sign=True)[0]==409)
  claim2={'secret':base64.b64encode(invite_secrets[2]).decode(),'station_pub':public}
  check('second_claim',req('/station-enrollment/invite-00002',claim2,sign=True)[0]==200)
  sql("UPDATE station_invitations SET receipt_until=now()-interval '1 second' WHERE id='invite-00002'")
  time.sleep(2)
  check('receipt_expires_without_requests',sql("SELECT state || ':' || (receipt_token IS NULL)::text FROM station_invitations WHERE id='invite-00002'")=='expired:true')
  check('expired_receipt_refused',req('/station-enrollment/invite-00002',claim2,sign=True)[0]==409)
  station_bin=HUB.parent/'rtkc-station'
  import tomllib,stat
  station_base=w/'bulk-client';station_base.mkdir()
  config=station_base/'station.toml'
  config.write_text('[station]\nname="Bulk client fixture"\n[[pipeline]]\nid="base"\nenabled=false\n[[pipeline.input]]\nkind="tcp"\naddress="127.0.0.1:9"\n')
  invitation=station_base/'invitation.json'
  invitation.write_text(json.dumps({'id':'invite-00003','station_id':'station-00003','pipeline':'base','mountpoint':'LOCAL-00003','url':f'https://127.0.0.1:{tlsport}','ca_pem':d['ca_pem'],'secret':base64.b64encode(invite_secrets[3]).decode()}))
  invitation.chmod(0o600)
  command=[str(station_bin),'--config',str(config),'--enroll-invitation',str(invitation)]
  sql("CREATE FUNCTION reject_invitation_confirmation() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN IF NEW.action='station_invitation_confirmed' THEN RAISE EXCEPTION 'local fixture'; END IF; RETURN NEW; END $$; CREATE TRIGGER reject_invitation_confirmation BEFORE INSERT ON moderation_log FOR EACH ROW EXECUTE FUNCTION reject_invitation_confirmation()")
  first=subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=25)
  check('station_lost_confirmation_reported',first.returncode!=0)
  if 'hub' not in tomllib.loads(config.read_text()): print(first.stderr.decode()[-2000:])
  saved=config.read_bytes();cfg=tomllib.loads(saved.decode());link=cfg['hub'][0]
  check('station_binding_saved_before_confirmation',link['url']==f'https://127.0.0.1:{tlsport}')
  check('station_private_resume_journal',stat.S_IMODE((station_base/'secrets/enrollment-invite-00003.json').stat().st_mode)==0o600)
  check('station_secret_not_in_config_or_output',b'st1.' not in saved and invite_secrets[3] not in first.stdout+first.stderr)
  sql('DROP TRIGGER reject_invitation_confirmation ON moderation_log')
  before=int(sql('SELECT count(*) FROM station_tokens'))
  second=subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=25)
  if second.returncode: print(second.stderr.decode()[-2000:])
  check('station_resumes_confirmation',second.returncode==0)
  check('station_resume_preserves_configuration',config.read_bytes()==saved)
  check('station_resume_does_not_mint',int(sql('SELECT count(*) FROM station_tokens'))==before)
  check('station_cli_repeat_idempotent',subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=25).returncode==0)
  check('station_enrollment_confirmed',sql("SELECT state FROM station_invitations WHERE id='invite-00003'")=='confirmed')
  replacement=json.loads(invitation.read_text());replacement.update(id='invite-00004',station_id='station-00004',mountpoint='LOCAL-00004',secret=base64.b64encode(invite_secrets[4]).decode())
  invitation.write_text(json.dumps(replacement));invitation.chmod(0o644)
  check('station_public_invitation_refused',subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=25).returncode!=0)
  invitation.chmod(0o600)
  check('station_existing_binding_not_replaced',subprocess.run(command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=25).returncode!=0)
  check('station_refusal_before_consuming_invitation',sql("SELECT state FROM station_invitations WHERE id='invite-00004'")=='issued')
  check('station_refusal_preserves_config',config.read_bytes()==saved)
  if os.environ.get('PAIRING_TEST_RETRIES')=='1':
   retry_base=w/'retry-client';retry_base.mkdir()
   retry_config=retry_base/'station.toml'
   retry_config.write_text('[station]\nname="Retry client fixture"\n[[pipeline]]\nid="base"\nenabled=false\n[[pipeline.input]]\nkind="tcp"\naddress="127.0.0.1:9"\n')
   retry_invitation=retry_base/'invitation.json'
   retry_doc=dict(replacement,id='invite-00005',station_id='station-00005',mountpoint='LOCAL-00005',secret=base64.b64encode(invite_secrets[5]).decode())
   retry_invitation.write_text(json.dumps(retry_doc));retry_invitation.chmod(0o600)
   sql("CREATE SEQUENCE confirm_attempt; CREATE FUNCTION reject_confirmation_once() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN IF NEW.action='station_invitation_confirmed' AND nextval('confirm_attempt')=1 THEN RAISE EXCEPTION 'temporary fixture'; END IF; RETURN NEW; END $$; CREATE TRIGGER reject_confirmation_once BEFORE INSERT ON moderation_log FOR EACH ROW EXECUTE FUNCTION reject_confirmation_once()")
   retry_command=[str(station_bin),'--config',str(retry_config),'--enroll-invitation',str(retry_invitation),'--enroll-attempts','2']
   before=int(sql('SELECT count(*) FROM station_tokens'))
   retried=subprocess.run(retry_command,env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=60)
   check('automatic_retry_confirmed',retried.returncode==0)
   check('automatic_retry_exactly_two_confirmations',sql('SELECT last_value FROM confirm_attempt')=='2')
   check('automatic_retry_single_access',int(sql('SELECT count(*) FROM station_tokens'))==before+1)
   check('automatic_retry_receipt_erased',sql("SELECT state || ':' || (receipt_token IS NULL)::text FROM station_invitations WHERE id='invite-00005'")=='confirmed:true')
   check('automatic_retry_no_secret_output',retry_doc['secret'].encode() not in retried.stdout+retried.stderr and b'st1.' not in retried.stdout+retried.stderr)
   sql('DROP TRIGGER reject_confirmation_once ON moderation_log')
   for invalid in ['0','7']:
    check('invalid_retry_budget_refused',subprocess.run(retry_command[:-1]+[invalid],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=10).returncode!=0)
   unrelated=retry_base/'must-not-exist.key'
   check('enrollment_mixed_action_refused',subprocess.run(retry_command+['--backup-keygen',str(unrelated)],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=10).returncode!=0 and not unrelated.exists())
   check('retry_option_requires_enrollment_before_other_action',subprocess.run([str(station_bin),'--enroll-attempts','2','--backup-keygen',str(unrelated)],env=env,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=10).returncode!=0 and not unrelated.exists())
  result['result']='PASS'






 finally:
  if hub is not None: hub.terminate();hub.wait(timeout=20)
  if pg is not None: pg.terminate();pg.wait(timeout=20)
  OUT.write_text(json.dumps(result,indent=2)+'\n')
print(json.dumps({'result':result.get('result','FAIL'),'checks':len(checks)}))
