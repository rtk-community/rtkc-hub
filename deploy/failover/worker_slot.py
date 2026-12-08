"""Serialized durable ownership of one prepared/active worker job.

Launch and isolation adapters are administrator-owned, independently bounded
operations. No persisted PID is ever reattached or signalled after restart.
"""
import copy
import secrets
import subprocess
import threading
from controller import Refused
from owned_job import OwnedJob
from prepared_job import PreparedJob


class WorkerSlot:
    def __init__(self, worker, store, launch, isolate):
        self.worker,self.store,self.launch,self.isolate=worker,store,launch,isolate
        self.lock=threading.RLock()
        self.prepared=self.job=self.process=None
        self.paths=None
        self.poisoned=False
        state=store.load()
        if (not isinstance(state,dict) or set(state)!={'schema','worker','generation','phase'}
                or type(state['schema']) is not int or state['schema']!=1
                or state['worker']!=worker or type(state['generation']) is not int or state['generation']<0
                or state['phase'] not in ('idle','prepared','starting','active','stopping','blocked')):
            raise Refused('worker journal identity refused')
        self.state=copy.deepcopy(state)
        if state['phase']!='idle':
            self.poisoned=True
            raise Refused('worker restart needs independent isolation and journal reconciliation')

    def _record(self,phase,generation=None):
        candidate={**self.state,'phase':phase}
        if generation is not None:candidate['generation']=generation
        self.store.save(candidate)
        self.state=candidate

    def prepare(self,generation,configuration,products,configuration_sha256,products_sha256):
        with self.lock:
            if (self.poisoned or self.state['phase']!='idle' or self.process is not None
                    or type(generation) is not int or generation<=self.state['generation']):
                raise Refused('fresh generation and idle owned slot required')
            prepared=PreparedJob(self.worker,generation,configuration,products,
                configuration_sha256,products_sha256,lambda:self.process is None)
            try:self._record('prepared',generation)
            except BaseException:prepared.close();self.poisoned=True;raise
            self.prepared=prepared
            self.paths=(configuration,products)

    def snapshot(self):
        with self.lock:
            if self.poisoned:raise Refused('worker slot blocked')
            if self.state['phase']=='prepared':return self.prepared.snapshot()
            if self.state['phase']=='active':return self.job.snapshot()
            raise Refused('worker has no observable prepared or active job')

    def start(self,generation,configuration_sha256,products_sha256):
        with self.lock:
            if self.poisoned or self.state['phase']!='prepared':raise Refused('prepared slot required')
            snapshot=self.prepared.snapshot()
            if (type(generation) is not int or generation!=self.state['generation']
                    or snapshot['ready'] is not True
                    or snapshot['configuration_sha256']!=configuration_sha256
                    or snapshot['products_sha256']!=products_sha256):
                raise Refused('prepared worker inputs changed')
            self.poisoned=True
            self._record('starting')  # Intent is durable before any launch.
            try:
                process=self.launch(self.worker,generation,*self.paths)
                if not isinstance(process,subprocess.Popen):raise Refused('owned child required')
                self.process=process
                self.job=OwnedJob(self.worker,generation,process,*self.paths)
                observed=self.job.snapshot()
                if (not observed['ready'] or observed['configuration_sha256']!=configuration_sha256
                        or observed['products_sha256']!=products_sha256):
                    raise Refused('launched worker identity mismatch')
                self._record('active')
                self.prepared.close();self.prepared=None
                self.poisoned=False
            except BaseException:
                self._record('blocked')
                # Never silently retry or pretend an uncertain launch was absent.
                raise

    def stop(self):
        with self.lock:
            if self.process is None:
                if self.poisoned:raise Refused('uncertain worker requires reconciliation')
                self._record('idle')
                if self.prepared:self.prepared.close();self.prepared=None
                return
            self.poisoned=True
            self._record('stopping')
            nonce=secrets.token_hex(32)
            proof=self.isolate(self.worker,self.state['generation'],nonce,self.process)
            if (not isinstance(proof,dict) or proof.get('stopped') is not True
                    or proof!={'worker':self.worker,'generation':self.state['generation'],'nonce':nonce,'stopped':True}
                    or self.process.poll() is None):
                self._record('blocked')
                raise Refused('owned process isolation not confirmed')
            self._record('idle')
            if self.job:self.job.close();self.job=None
            if self.prepared:self.prepared.close();self.prepared=None
            self.process=None;self.paths=None;self.poisoned=False

    def close(self):
        with self.lock:
            if self.process is not None or not self.poisoned:self.stop()
            if self.job:self.job.close()
            if self.prepared:self.prepared.close()
