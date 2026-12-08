"""Actual local Hub/Postgres and private Unix maintenance service; fake Docker adapter."""
import hashlib,json,os,pathlib,sys,tempfile,threading,uuid
from hub_fixture import HubFixture
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[2]/'deploy/failover'))
from maintenance_jobs import ResourceJob
from maintenance_service import MaintenanceService
from state import StateStore
from test_maintenance_jobs import ResourceAdapter
checks=[]
def check(n,v):checks.append({'name':n,'passed':bool(v)});assert v,n
with tempfile.TemporaryDirectory() as td:
    root=pathlib.Path(td);root.chmod(0o700)
    for name in ('state','socket'):(root/name).mkdir(mode=0o700)
    with StateStore(str(root/'state')) as store:
        store.save({'schema':1,'phase':'idle'});adapter=ResourceAdapter();job=ResourceJob(store,adapter)
        with MaintenanceService(job,str(root/'socket')) as svc:
            stop=threading.Event();thread=threading.Thread(target=svc.run,args=(stop,),daemon=True);thread.start()
            class Fixture(HubFixture):
                def spawn(self,args,env,name):
                    if name=='hub':env={**env,'HOST_MAINTENANCE_SOCKET':str(root/'socket/control.sock')}
                    return super().spawn(args,env,name)
            try:
                with Fixture() as h:
                    sha=hashlib.sha256(h.binary.read_bytes()).hexdigest()
                    def req(path,body=None):return h.request(path,body,h.token)
                    data={'capacity':{'online_cpu_ids':[0,2,4,6],'memory_bytes':8*1024**3}}
                    h.sql("INSERT INTO host_metrics(at,data) VALUES(now(),'"+json.dumps(data)+"'::jsonb)")
                    policy=dict(expected_revision=0,cpus=2,memory_mib=4096,cpuset=[0,2],confirmed=True)
                    check('save',req('/host/resources',policy)[0]==200)
                    check('private_controller_available',req('/host/resources')[1]['application_available'])
                    command=dict(request_id=str(uuid.uuid4()),expected_revision=1,confirmed=True)
                    check('anonymous_denied',h.request('/host/resources/apply',command)[0]==401)
                    check('confirmation_required',req('/host/resources/apply',{**command,'confirmed':False})[0]==400)
                    check('old_revision_refused',req('/host/resources/apply',{**command,'expected_revision':2})[0]==409)
                    code,result=req('/host/resources/apply',command)
                    check('verified_application',code==200 and result['applied'] and result['outcome']=='applied')
                    check('only_target_recreated',adapter.events==['close','stop','recreate','start'])
                    check('completed_budget_not_offered_again',not req('/host/resources')[1]['application_available'])
                    check('no_publication',store.load()['publication_allowed'] is False)
                    check('duplicate_refused',req('/host/resources/apply',command)[0]==409)
                    h.sql("UPDATE resource_applications SET outcome='uncertain' WHERE revision=1")
                    events=adapter.events[:]
                    check('reconcile_observed_result',req('/host/resources/reconcile',command)[1]['reconciled'])
                    check('reconcile_never_recreates',adapter.events==events)
                    check('new_policy',req('/host/resources',{**policy,'expected_revision':1})[0]==200)
                    check('new_revision_can_apply',req('/host/resources')[1]['application_available'])
                    adapter.fail='start'
                    code,result=req('/host/resources/apply',{**command,'request_id':str(uuid.uuid4()),'expected_revision':2})
                    check('lost_ack_uncertain',code==200 and result['outcome']=='uncertain' and not result['applied'])
                    check('uncertain_blocks_new_policy',req('/host/resources',{**policy,'expected_revision':2})[0]==409)
                    state=req('/host/resources')[1];check('uncertain_visible',not state['application_available'] and state['application']['outcome']=='uncertain')
                    check('audit_records',h.sql("SELECT count(*) FROM moderation_log WHERE action='resources.apply_requested'")=='2')
                    check('status_no_container_secrets','old_container' not in json.dumps(state))
            finally:stop.set();thread.join(3)
report={'result':'PASS','checks':checks,'hub_sha256':sha,'scope':'Real Hub/PostgreSQL/Unix socket and durable journals; simulated container operations, no real Docker or Ginan'}
pathlib.Path(os.environ['PAIRING_REPORT_FILE']).write_text(json.dumps(report,indent=2)+'\n');print(json.dumps({'result':'PASS','checks':len(checks)}))
