"""Private same-user maintenance socket; explicitly installed, no auto discovery.

Adapters must use the actual shared writer/compute locks. This service never
supplies an adapter or invents healthy/stopped evidence when one is missing.
"""
import socket
from management import ControllerService
from controller import Refused

class MaintenanceService(ControllerService):
    def __init__(self,resource_job,directory,storage_job=None,plan_store=None):
        self.job=resource_job;self.storage=storage_job;self.plans=plan_store
        super().__init__(None,None,directory,None)
    def dispatch(self,request):
        if not isinstance(request,dict):raise Refused('object required')
        if request=={'command':'resource_status'} and self.job is not None:
            s=self.job.store.load()
            return {k:s[k] for k in ('phase','revision','budget','publication_allowed') if k in s}|{'available':True}
        if set(request)=={'command','revision','budget'} and request['command']=='resource_apply' and self.job is not None:
            result=self.job.apply(request['revision'],request['budget'])
            return {k:result[k] for k in ('phase','revision','budget','publication_allowed')}
        if self.storage is not None and self.plans is not None:
            if request=={'command':'storage_status'}:
                state=self.storage.store.load();registry=self.storage.io.registry()
                return {'available':state['phase']=='idle','phase':state['phase'],'datasets':registry['datasets'],'targets':registry['targets']}
            if set(request)=={'command','dataset','target'} and request['command']=='storage_preview':
                if self.storage.store.load()!= {'schema':1,'phase':'idle'}:raise Refused('storage reconciliation required')
                plan=self.storage.preview(request['dataset'],request['target'])
                self.plans.save(plan)
                return {'plan_token':plan['plan_sha256'],'files':plan['plan']['files'],'bytes':plan['plan']['bytes']}
            if set(request)=={'command','plan_token'} and request['command']=='storage_apply':
                plan=self.plans.load()
                if plan.get('plan_sha256')!=request['plan_token']:raise Refused('confirmed plan changed')
                result=self.storage.apply(plan['plan'],request['plan_token'])
                return {'phase':result['phase'],'original_retained':result['original_retained']}
        raise Refused('maintenance operation refused')
    def run(self,stop):
        while not stop.is_set():
            try:connection,_=self.socket.accept()
            except socket.timeout:continue
            with connection:self.handle(connection)
