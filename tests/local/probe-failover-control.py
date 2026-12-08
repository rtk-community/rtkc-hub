"""Actual Hub/PG and private Unix controller fixture; no deployment or remote action."""
import hashlib,json,os,socket,tempfile,threading,uuid
from pathlib import Path
from hub_fixture import HubFixture
checks=[]
def check(name,v):checks.append(dict(name=name,passed=bool(v)));assert v,name
report=dict(scope='Local Hub/PostgreSQL plus simulated private Unix controller; no physical failover',checks=checks)
with tempfile.TemporaryDirectory(prefix='control-fixture-') as tmp:
 os.chmod(tmp,0o700);path=str(Path(tmp)/'control.sock');listener=socket.socket(socket.AF_UNIX);listener.bind(path);os.chmod(path,0o600);listener.listen(8);listener.settimeout(.2)
 stop=threading.Event();requests=[];role='standby';generation=1
 def run():
  global role,generation
  while not stop.is_set():
   try:c,_=listener.accept()
   except socket.timeout:continue
   with c:
    c.settimeout(2);raw=b''
    while not raw.endswith(b'\n'):raw+=c.recv(1024)
    v=json.loads(raw);requests.append(v)
    if v['command']=='promote':role='active';generation=2
    if v['command']=='rejoin':role='standby';generation=3;continue # Simulate effect followed by lost ACK.
    c.sendall((json.dumps(dict(ok=True,status=dict(role=role,generation=generation,authority_revoked=False,secret='NEVER-RETURN')))+'\n').encode())
 thread=threading.Thread(target=run);thread.start()
 class Fixture(HubFixture):
  def spawn(self,args,env,name):
   if name=='hub':env={**env,'FAILOVER_CONTROL_SOCKET':path}
   super().spawn(args,env,name)
 try:
  with Fixture() as h:
   report['hub_sha256']=hashlib.sha256(h.binary.read_bytes()).hexdigest()
   def api(body=None):return h.request('/host/redundancy/control',body,h.token)
   check('anonymous_denied',h.request('/host/redundancy/control')[0]==401 and len(requests)==0)
   code,data=api();check('private_status',code==200 and data['available'] and data['status']['generation']==1 and 'NEVER' not in json.dumps(data))
   body=dict(request_id=str(uuid.uuid4()),command='shell',expected_generation=1)
   check('unknown_command_denied',api(body)[0]==400)
   body['command']='promote';check('caller_evidence_denied',api({**body,'observation':{}})[0]==400)
   code,data=api(body);check('promotion_acknowledged',code==200 and data['outcome']=='acknowledged' and not data['retry_allowed'] and data['status']['generation']==2)
   check('one_mutation',sum(x['command']=='promote' for x in requests)==1)
   check('same_id_no_retry',api(body)[0]==409)
   check('new_id_same_generation_no_retry',api({**body,'request_id':str(uuid.uuid4())})[0]==409)
   check('still_one_mutation',sum(x['command']=='promote' for x in requests)==1)
   check('acknowledged_intent',h.sql("SELECT outcome FROM failover_requests")=='acknowledged')
   body=dict(request_id=str(uuid.uuid4()),command='rejoin',expected_generation=2)
   code,data=api(body);check('lost_ack_uncertain',code==200 and data['outcome']=='uncertain' and data['status'] is None and not data['retry_allowed'])
   check('lost_ack_no_repeat',api(body)[0]==409 and sum(x['command']=='rejoin' for x in requests)==1)
   check('query_after_lost_ack',api()[1]['status']['generation']==3)
   check('audit_sanitized','NEVER' not in h.sql("SELECT details::text FROM moderation_log WHERE action LIKE 'failover_%'"))
   check('four_audit_records',h.sql("SELECT count(*) FROM moderation_log WHERE action LIKE 'failover_%'")=='4')
  report['result']='PASS'
 finally:
  stop.set();thread.join(3);listener.close();check('controller_fixture_stopped',not thread.is_alive())
  Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(dict(result=report.get('result','FAIL'),checks=len(checks))))

