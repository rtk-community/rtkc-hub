"""Real local Docker resource recreation, isolated disposable sleep containers only."""
import contextlib,json,os,pathlib,sys,tempfile,uuid
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[2]/'deploy/failover'))
from docker_resources import LocalDocker
from maintenance_jobs import ResourceJob
from state import StateStore
checks=[];owned=[]
def check(n,v):checks.append({'name':n,'passed':bool(v)});assert v,n
# Read an already installed local image. No pulls, networks, mounts or other containers.
image=LocalDocker.request('GET','/images/debian:13/json')['Id'];scope=uuid.uuid4().hex
class TrackedDocker(LocalDocker):
    def create(self,budget):
        identifier=super().create(budget);owned.append(identifier);return identifier
backend=TrackedDocker(scope,image,['sleep','600'])
class Adapter:
    def __init__(self):self.closed=False
    def exclusive(self):return contextlib.nullcontext() # simulated site exclusion, explicit limitation
    def authoritative(self):return True # fixture only; no real publication authority
    def close_publication(self):self.closed=True;return True
    def __getattr__(self,name):return getattr(backend,name)
try:
    original={'cpus':.5,'memory_mib':256,'cpuset':[]};old=backend.create(original);backend.current=old;backend.start(old)
    check('initial_running',backend.inspect(old)['running'])
    with tempfile.TemporaryDirectory() as td:
        pathlib.Path(td).chmod(0o700)
        with StateStore(td) as store:
            store.save({'schema':1,'phase':'idle'});a=Adapter();budget={'cpus':1.,'memory_mib':384,'cpuset':[]}
            result=ResourceJob(store,a).apply(1,budget);new=result['new_container'];
            check('new_identity',new!=old);check('old_stopped_retained',backend.stopped(old));check('new_running_and_exact_limits',backend.inspect(new)=={'container_id':new,'service':'ginan','running':True,'budget':budget});check('no_publication',a.closed and not result['publication_allowed'])
            try:LocalDocker('0'*32,image,['sleep','600']).stop(new)
            except ValueError:rejected=True
            else:rejected=False
            check('foreign_scope_refused',rejected)
            check('replacement_is_current',backend.observe()['container_id']==new)
            second_budget={'cpus':.75,'memory_mib':320,'cpuset':[]}
            second=ResourceJob(store,a).apply(2,second_budget)
            check('next_revision_stops_replacement',second['old_container']==new and backend.stopped(new))
            check('next_revision_exact_limits',backend.inspect(second['new_container'])['budget']==second_budget)
finally:
    # Cleanup only IDs whose exact ownership, image, command and isolation match.
    for identifier in reversed(owned):
        backend.owned(identifier);backend.request('DELETE','/containers/'+identifier+'?force=true')
report={'result':'PASS','checks':checks,'image_id':image,'scope':'Real local Docker sleep containers, network none, no volumes. Site authority/publication/exclusion simulated; not actual Ginan or deployment qualification.','cleanup':'only exact owned IDs removed'}
pathlib.Path(os.environ['LOCAL_DOCKER_REPORT']).write_text(json.dumps(report,indent=2)+'\n');print(json.dumps({'result':'PASS','checks':len(checks)}))
