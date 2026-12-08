"""Actual two-caster + nginx loopback proof. No real credentials or remote peers."""
import base64,hashlib,json,os,pathlib,socket,ssl,subprocess,tempfile,time
from plan import render

def port():
 with socket.socket() as s:s.bind(('127.0.0.1',0));return s.getsockname()[1]
def wait_port(p,proc):
 for _ in range(100):
  if proc.poll() is not None:raise RuntimeError('fixture process exited')
  try:
   with socket.create_connection(('127.0.0.1',p),timeout=.1):return
  except OSError:time.sleep(.05)
 raise RuntimeError('fixture listener timeout')
def request(p,name=None,tls=False):
 s=socket.create_connection(('127.0.0.1',p),timeout=2)
 if name is not None or tls:s=ssl._create_unverified_context().wrap_socket(s,server_hostname=name)
 with s:
  s.sendall(b'GET / HTTP/1.1\r\nHost: fixture\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP local-proof\r\nConnection: close\r\n\r\n')
  out=b''
  while len(out)<65536:
   chunk=s.recv(4096)
   if not chunk:break
   out+=chunk
  return out

def main():
 caster=pathlib.Path(os.environ['CASTER_BINARY']).resolve();nginx=pathlib.Path(os.environ['NGINX_BINARY']).resolve();module=pathlib.Path(os.environ['NGINX_MODULE']).resolve()
 checks=[];report={'scope':'Real caster and nginx; PC loopback; synthetic table only','checks':checks,'caster_sha256':hashlib.sha256(caster.read_bytes()).hexdigest(),'nginx_sha256':hashlib.sha256(nginx.read_bytes()).hexdigest()}
 def check(n,v):checks.append({'name':n,'passed':bool(v)});assert v,n
 try:
  with tempfile.TemporaryDirectory(prefix='public-casters-') as tmp:
   root=pathlib.Path(tmp);processes=[];logs=[];sources=[]
   try:
    allocated=set()
    def unique():
     while True:
      p=port()
      if p not in allocated:allocated.add(p);return p
    tls=unique();rows=[];alloc={}
    for name in ('one','two'):
     identity='pc_'+name;rows.append(dict(id=identity,domain=name+'.example.org',plain_port=unique(),tls_port=tls,desired_state='enabled',revision=1));alloc[identity]={k:unique() for k in ('ingress','admin','termination')}
    candidate=render(rows,alloc,{r['id']:1 for r in rows},str(root))
    for name in ('one','two'):
     identity='pc_'+name;d=root/identity;d.mkdir(mode=0o700)
     config=json.loads(candidate['files'][identity+'/caster.json']);config['log']=str(d/'caster.log');config['access_log']=str(d/'access.log')
     (d/'caster.json').write_text(json.dumps(config));(d/'host.auth').write_text('');(d/'source.auth').write_text('admin:admin:fixture-only\n'+''.join(m+':fixture:fixture-only\n' for m in [name.upper(),'SHARED']));(d/'blocklist').write_text('127.0.0.1 -1\n')
     (d/'sourcetable.dat').write_text(''.join('STR;'+mount+';Fixture;RTCM 3.3;;2;GPS;FIXTURE;FRA;0;0;0;0;fixture;none;N;N;;\n' for mount in [name.upper(),'SHARED']))
     subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-subj','/CN='+name+'.example.org','-days','1','-keyout',str(d/'privkey.pem'),'-out',str(d/'fullchain.pem')],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=10)
     log=open(d/'process.log','wb');logs.append(log);proc=subprocess.Popen([str(caster),'-c',str(d/'caster.json')],stdout=log,stderr=log);processes.append(proc);wait_port(alloc[identity]['admin'],proc)
    # Only address substitution for the test: all public-facing listeners loopback.
    stream=candidate['stream_include']
    for p in [tls]+[r['plain_port'] for r in rows]:stream=stream.replace('listen '+str(p)+';','listen 127.0.0.1:'+str(p)+';')
    conf=root/'nginx.conf';conf.write_text('load_module '+str(module)+';\npid '+str(root/'nginx.pid')+';\nerror_log '+str(root/'nginx.log')+';\nevents {}\nstream {\n'+stream+'}\n')
    tested=subprocess.run([str(nginx),'-t','-p',str(root),'-c',str(conf)],capture_output=True,timeout=10);check('nginx_candidate_syntax',tested.returncode==0)
    proc=subprocess.Popen([str(nginx),'-p',str(root),'-c',str(conf),'-g','daemon off; master_process off;'],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);processes.append(proc);wait_port(tls,proc)
    for r in rows:
     for mount in [r['domain'].split('.')[0].upper(),'SHARED']:
      s=socket.create_connection(('127.0.0.1',tls),timeout=2)
      s=ssl._create_unverified_context().wrap_socket(s,server_hostname=r['domain']);sources.append(s)
      auth=base64.b64encode(b'fixture:fixture-only').decode()
      s.sendall(('POST /'+mount+' HTTP/1.1\r\nHost: '+r['domain']+'\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP fixture\r\nAuthorization: Basic '+auth+'\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nx\r\n').encode())
      check(r['id']+'_'+mount+'_upload_accepted',b'200' in s.recv(4096))
    for r in rows:
     name=r['domain'].split('.')[0];other='TWO' if name=='one' else 'ONE'
     for protocol in ('clear','tls'):
      data=request(r['plain_port'] if protocol=='clear' else tls,None if protocol=='clear' else r['domain'])
      check(name+'_'+protocol+'_isolated_table',b'STR;'+name.upper().encode()+b';' in data and b'STR;SHARED;' in data and b'STR;'+other.encode()+b';' not in data)
    for name in ('unknown.example.org',''):
     try:data=request(tls,name or None,tls=True);refused=not data
     except (OSError,ssl.SSLError):refused=True
     check('unknown_sni_rejected' if name else 'tls_without_sni_rejected',refused)
    report['result']='PASS'
   finally:
    if report.get("result") != "PASS":
     for logpath in root.glob("pc_*/*.log"):
      print(logpath.name,logpath.read_text(errors="replace")[-2000:])
    for s in sources:s.close()
    for proc in reversed(processes):
     if proc.poll() is None:
      proc.terminate()
      try:proc.wait(timeout=5)
      except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=5)
    for log in logs:log.close()
 finally:pathlib.Path(os.environ['REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n')
 print(json.dumps({'result':report.get('result','FAIL'),'checks':len(checks)}))
if __name__=='__main__':main()
