"""Local maintenance transactions. Installation adapters own writer/service locks.

No operation is enabled without an explicit adapter. Unknown outcomes are durable
and never replayed automatically; neither transaction grants GNSS publication.
"""
import hashlib
import json
import math
import re
import secrets
import time


def digest(value):
    return hashlib.sha256(json.dumps(value,sort_keys=True,separators=(',',':'),allow_nan=False).encode()).hexdigest()


def budget_valid(b, capacity):
    if not isinstance(b,dict) or set(b)!={'cpus','memory_mib','cpuset'}:raise ValueError('budget schema')
    ids=capacity.get('online_cpu_ids');memory=capacity.get('memory_bytes')
    if not isinstance(ids,list) or not 2<=len(ids)<=4096 or any(type(x)is not int or x<0 for x in ids) or len(set(ids))!=len(ids):raise ValueError('capacity unknown')
    cpus=b['cpus'];ram=b['memory_mib'];chosen=b['cpuset']
    if type(cpus) not in (int,float) or not math.isfinite(cpus) or not .1<=cpus<=len(ids)-1:raise ValueError('CPU reserve')
    if type(memory)is not int or type(ram)is not int or ram<256 or ram*1048576+2147483648>memory:raise ValueError('memory reserve')
    if not isinstance(chosen,list) or len(chosen)>4096 or any(type(x)is not int for x in chosen) or len(set(chosen))!=len(chosen) or not set(chosen)<=set(ids):raise ValueError('CPU selection')
    if chosen and (len(chosen)>=len(ids) or cpus>len(chosen)):raise ValueError('CPU reserve')


class ResourceJob:
    def __init__(self,store,adapter):self.store,self.io=store,adapter
    def apply(self,revision,budget):
        if type(revision)is not int or not 1<=revision<=9007199254740991:raise ValueError('revision')
        previous=self.store.load()
        if not isinstance(previous,dict) or type(previous.get('schema'))is not int or previous.get('schema')!=1:raise ValueError('invalid journal')
        if previous.get('phase')=='idle' and previous!={'schema':1,'phase':'idle'}:raise ValueError('invalid initial journal')
        if previous.get('phase')=='applied' and (type(previous.get('revision'))is not int or previous['revision']<1 or previous.get('publication_allowed')is not False):raise ValueError('invalid completed journal')
        if previous.get('phase') not in ('idle','applied') or revision<=previous.get('revision',0):raise ValueError('reconciliation or newer revision required')
        # The adapter lock must be the SAME exclusion used by compute handover.
        with self.io.exclusive():
            if self.io.authoritative() is not True:raise ValueError('authority unavailable')
            before=self.io.observe()
            budget_valid(budget,before['capacity'])
            old=before.get('container_id')
            if not isinstance(old,str) or not re.fullmatch('[0-9a-f]{64}',old) or before.get('service')!='ginan':raise ValueError('exact Ginan identity required')
            state={'schema':1,'phase':'intent','revision':revision,'budget':budget,'old_container':old}
            self.store.save(state)
            try:
                if self.io.close_publication() is not True:raise ValueError('publication closure not proved')
                self.io.stop(old)
                if self.io.stopped(old) is not True:raise ValueError('stop not proved')
                if self.io.authoritative() is not True:raise ValueError('authority changed')
                # Capacity is rechecked immediately before recreation.
                refreshed=self.io.observe()
                if refreshed.get('container_id')!=old or refreshed.get('service')!='ginan':raise ValueError('target identity changed')
                budget_valid(budget,refreshed['capacity'])
                state={**state,'phase':'recreating'};self.store.save(state)
                new=self.io.recreate(old,budget)
                if not isinstance(new,str) or not re.fullmatch('[0-9a-f]{64}',new) or new==old:raise ValueError('new container identity missing')
                state={**state,'phase':'starting','new_container':new};self.store.save(state)
                if self.io.authoritative() is not True:raise ValueError('authority changed')
                self.io.start(new)
                observed=self.io.inspect(new)
                if observed!={'container_id':new,'service':'ginan','running':True,'budget':budget}:raise ValueError('applied limits not verified')
                if self.io.authoritative() is not True:raise ValueError('authority changed after start')
                state={**state,'phase':'applied','publication_allowed':False};self.store.save(state)
                return state
            except BaseException:
                # Preserve exact phase/IDs, even after a lost create/start acknowledgement.
                self.store.save({**state,'phase':'uncertain','last_phase':state['phase'],'publication_allowed':False})
                raise


class StorageJob:
    def __init__(self,store,copy_store,adapter,clock=time.monotonic,*,postgres=None,postgres_services=None):
        self.store,self.copy_store,self.io=store,copy_store,adapter
        self.clock=clock;self.session=secrets.token_hex(32)
        self.postgres = dict(postgres or {})
        self.postgres_services = dict(postgres_services or {})
        for dataset, service in self.postgres_services.items():
            if dataset not in self.postgres or service.identifier != self.postgres[dataset][1]:
                raise ValueError('PostgreSQL service identity mismatch')
    def database_evidence(self, dataset, source):
        # Database controls and cluster identity come from the private installation.
        if dataset not in self.postgres:
            return None
        control, identifier = self.postgres[dataset]
        if control.data != source:
            raise ValueError('registered PostgreSQL source changed')
        return control.clean(identifier)

    def preview(self,dataset,target):
        from storage_copy import open_directory,scan
        with self.io.exclusive(dataset):
            selection=self.io.resolve(dataset,target)
            if selection.get('target_kind')!='ssd' or selection.get('writable') is not True:raise ValueError('identified writable SSD required')
            database = self.database_evidence(dataset, selection['source'])
            fd=open_directory(selection['source'])
            try:
                entries=scan(fd);manifest=digest(entries)
            finally:
                import os
                os.close(fd)
            now=self.clock()
            if not math.isfinite(now):raise ValueError('monotonic clock required')
            plan={'session':self.session,'created_monotonic':now,'nonce':secrets.token_hex(32),'dataset':dataset,'target':target,'selection':selection,'manifest':manifest,'files':len(entries),'bytes':sum(e.get('bytes',0) for e in entries)}
            if database is not None:
                plan['database'] = database
            return {'plan':plan,'plan_sha256':digest(plan)}
    def apply(self,plan,confirmed_digest):
        from storage_copy import prepare_copy
        if digest(plan)!=confirmed_digest or self.store.load()!= {'schema':1,'phase':'idle'}:raise ValueError('confirmed idle plan required')
        now=self.clock();created=plan.get('created_monotonic')
        if plan.get('session')!=self.session or type(created) not in (int,float) or not math.isfinite(now) or not 0<=now-created<=300:raise ValueError('preview expired or controller restarted')
        dataset,target=plan['dataset'],plan['target']
        state = None
        service = self.postgres_services.get(dataset)
        try:
            # Keep admission closed and data exclusive through verified switching.
            # Release before restarting producers: they must acquire shared leases.
            with self.io.exclusive(dataset):
                if self.io.resolve(dataset,target)!=plan['selection']:
                    raise ValueError('storage identities changed')
                if service is not None:
                    service.prepare_switch()
                state={'schema':1,'phase':'intent','plan_sha256':confirmed_digest,'dataset':dataset,'target':target}
                self.store.save(state)
                self.io.freeze(dataset)
                if self.io.quiescent(dataset) is not True:
                    raise ValueError('writer/database consistency not proved')
                selection=plan['selection']
                if self.io.resolve(dataset,target)!=selection:
                    raise ValueError('storage identities changed')
                if self.database_evidence(dataset, selection['source']) != plan.get('database'):
                    raise ValueError('PostgreSQL evidence changed')
                copied=prepare_copy(self.copy_store,selection['source'],selection['destination'],expected_manifest=plan['manifest'])
                state={**state,'phase':'verified','candidate':copied['candidate']};self.store.save(state)
                if self.io.quiescent(dataset) is not True or self.io.resolve(dataset,target)!=selection:
                    raise ValueError('quiescence or identity lost')
                if self.database_evidence(dataset, selection['source']) != plan.get('database'):
                    raise ValueError('PostgreSQL evidence lost before switch')
                state={**state,'phase':'switching'};self.store.save(state)
                if service is None:
                    self.io.switch(dataset,selection,copied['candidate'])
                    if self.io.location_matches(dataset,selection,copied['candidate']) is not True:
                        raise ValueError('switch unverified')
                else:
                    from pathlib import Path
                    candidate = str(Path(selection['destination']) / copied['candidate'])
                    service.switch(selection['source'], candidate)
                    if service.configuration.load() != {'data_directory': candidate}:
                        raise ValueError('PostgreSQL switch unverified')
                state={**state,'phase':'resuming'};self.store.save(state)
            if service is not None:
                service.resume(candidate)
            self.io.resume(dataset)
            if self.io.healthy(dataset) is not True:
                raise ValueError('resume unverified')
            state={**state,'phase':'applied','original_retained':True};self.store.save(state)
            return state
        except BaseException:
            if state is not None:
                self.store.save({**state,'phase':'uncertain','last_phase':state['phase']})
            raise
