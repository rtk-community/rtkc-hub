"""Actual Hub/Postgres + Unix controller + verified temp-directory copy; simulated writer lifecycle."""
import hashlib,json,os,pathlib,sys,threading
from hub_fixture import HubFixture
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[2]/'deploy/failover'))
from maintenance_jobs import StorageJob
from maintenance_service import MaintenanceService
from test_maintenance_jobs import Jobs
checks=[]
def check(n,v):checks.append({'name':n,'passed':bool(v)});assert v,n
fixture=Jobs();fixture.setUp()
try:
    a,source,target=fixture.storage();a.registry=lambda:{'datasets':[{'id':'archives','path':'NEVER_EXPORT'}],'targets':[{'id':'ssd-one','kind':'ssd','free_bytes':10000000000}]}
    job=StorageJob(fixture.store,fixture.copy,a);plan=fixture.journal('plans');directory=fixture.root/'socket';directory.mkdir(mode=0o700)
    with MaintenanceService(None,str(directory),job,plan) as svc:
        stop=threading.Event();thread=threading.Thread(target=svc.run,args=(stop,),daemon=True);thread.start()
        class Fixture(HubFixture):
            def spawn(self,args,env,name):
                if name=='hub':env={**env,'HOST_MAINTENANCE_SOCKET':str(directory/'control.sock')}
                return super().spawn(args,env,name)
        try:
            with Fixture() as h:
                sha=hashlib.sha256(h.binary.read_bytes()).hexdigest()
                def api(body):return h.request('/host/storage',body,h.token)
                check('anonymous_refused',h.request('/host/storage',{'command':'status'})[0]==401)
                c,d=api({'command':'status'});check('registered_targets_only',c==200 and d['available'] and 'NEVER_EXPORT' not in json.dumps(d))
                check('arbitrary_path_refused',api({'command':'preview','dataset':'/tmp/other','target':'ssd-one'})[0]==400)
                c,p=api({'command':'preview','dataset':'archives','target':'ssd-one'});check('preview_no_freeze',c==200 and a.events==[] and p['bytes']>0)
                body={'command':'apply','plan_token':p['plan_token'],'confirmed':True}
                check('confirmation_required',api({**body,'confirmed':False})[0]==400)
                c,r=api(body);check('applied_after_verified_copy',c==200 and r['phase']=='applied' and r['original_retained'])
                check('actual_bytes_match',(a.path/'sample').read_bytes()==(source/'sample').read_bytes())
                check('writer_order',a.events==['freeze','switch','resume'])
                check('old_source_retained',source.exists())
                check('no_replay',api(body)[0]==409)
                check('state_visible',api({'command':'status'})[1]['phase']=='applied')
                check('audited_intent',h.sql('SELECT count(*) FROM storage_applications')=='1')
        finally:stop.set();thread.join(3)
finally:fixture.tearDown()
report={'result':'PASS','checks':checks,'hub_sha256':sha,'scope':'Actual local Hub/Postgres/socket/temp-file copy. Writer freeze, device identity and configuration switch simulated; no real SSD, database migration or hardware.'}
pathlib.Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n');print(json.dumps({'result':'PASS','checks':len(checks)}))
