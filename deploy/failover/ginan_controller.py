"""Independent Ginan worker handover protocol, driven only by the active Hub.

No GNSS engine changes. A restarted worker starts cold; a running process or a
good score is never accepted here as proof of convergence or product validity.
The ingress adapter must reject every output from an older generation.
"""
import copy
import secrets
import time
import math
from controller import Refused


class GinanController:
    def __init__(self, workers, store, adapter, monotonic=time.monotonic, failure_seconds=30):
        if len(workers) != 2 or len(set(workers)) != 2:
            raise Refused('two distinct worker identities required')
        if type(failure_seconds) is not int or not 30<=failure_seconds<=300:
            raise Refused('failure window must be 30..300 seconds')
        self.workers, self.store, self.io = tuple(workers), store, adapter
        self.clock,self.failure_seconds=monotonic,failure_seconds
        self.failed_since=None
        self.last_tick=None
        self.poisoned = False
        # A standby must never close the active Hub's ingress, even on load failure.
        if self.io.hub_is_authoritative() is not True:
            raise Refused('active Hub authority required')
        try:
            self.state = copy.deepcopy(store.load())
            self._validate_state()
        except Exception:
            self.poisoned = True
            self.io.deny_outputs()
            raise
        if self.state['phase']!='idle':
            self.poisoned = True
            self.io.deny_outputs()
            self._record('blocked','controller_restart_requires_reconciliation')

    def _validate_state(self):
        s = self.state
        if (not isinstance(s,dict) or type(s.get('schema')) is not int or s.get('schema')!=1 or s.get('kind')!='ginan'
                or type(s.get('generation')) is not int or s['generation']<0
                or s.get('phase') not in ('idle','preparing','converging','publishing','blocked')
                or s.get('worker') not in (None,*self.workers)):
            raise Refused('invalid compute state')

    def _record(self, phase, reason, **changes):
        next_state={**copy.deepcopy(self.state),**changes,'phase':phase,'reason':reason}
        self.store.save(next_state)
        self.state=next_state

    def handover(self, worker, configuration_sha256, products_sha256):
        if self.io.hub_is_authoritative() is not True:
            raise Refused('active Hub authority required')
        if worker not in self.workers or self.state['phase']=='preparing':
            raise Refused('worker not admitted')
        for digest in (configuration_sha256,products_sha256):
            if not isinstance(digest,str) or len(digest)!=64 or any(c not in '0123456789abcdef' for c in digest):
                raise Refused('exact configuration and product fingerprints required')
        old=self.state['worker']; generation=self.state['generation']+1
        nonce=secrets.token_hex(32)
        # Close before writing intent: a disk failure must not leave old admission alive.
        self.poisoned = True
        try:
            self.io.deny_outputs()
            self._record('preparing','handover_intent',generation=generation,
                         configuration_sha256=configuration_sha256,products_sha256=products_sha256)
            if old is not None:
                proof=self.io.fence_worker(old,nonce)
                if (not isinstance(proof,dict) or proof.get('stopped') is not True
                        or proof!={'worker':old,'nonce':nonce,'stopped':True}):
                    raise Refused('old worker stop not verified')
            if self.io.hub_is_authoritative() is not True:
                raise Refused('Hub authority changed during handover')
            # The new identity is persisted before the launch: crash recovery knows whom to fence.
            self._record('preparing','cold_launch_intent',worker=worker)
            self.io.start_cold(worker,generation,configuration_sha256,products_sha256)
            self._record('converging','cold_start_requires_fresh_qualification')
            self.poisoned = False
            self.failed_since=None
        except BaseException:
            self.io.deny_outputs()
            self._record('blocked','handover_failed')
            raise

    def admit(self, evidence):
        s=self.state
        if self.poisoned or self.io.hub_is_authoritative() is not True or s['phase']!='converging':
            raise Refused('no converging authoritative job')
        if not isinstance(evidence, dict):
            raise Refused('structured job evidence required')
        expected={k:s[k] for k in ('worker','generation','configuration_sha256','products_sha256')}
        if type(evidence.get('generation')) is not int or any(evidence.get(k)!=v for k,v in expected.items()):
            raise Refused('job identity mismatch')
        # Verification includes freshness, provenance, allowed systems and product completeness.
        # It must be independent of the reported score and never be a test-only production bypass.
        if self.io.verify_products(evidence) is not True:
            raise Refused('fresh products not independently qualified')
        self.poisoned = True
        try:
            if self.io.hub_is_authoritative() is not True:
                raise Refused('Hub authority changed before publication')
            self._record('publishing','products_admitted')
            self.io.allow_outputs(s['worker'],s['generation'])
            self.poisoned = False
        except BaseException:
            self.io.deny_outputs()
            self._record('blocked','publication_failed')
            raise

    def accepts(self, worker, generation):
        return (not self.poisoned and self.io.hub_is_authoritative() is True and self.state['phase']=='publishing'
                and worker==self.state['worker'] and type(generation) is int
                and generation==self.state['generation'])

    def tick(self, observation):
        """Called by an authenticated, bounded health collector every five seconds.

        Missing/unknown reports and Hub-wide network failures do not establish a
        worker failure. No automatic rejoin/failback or publication after restart.
        """
        now=self.clock()
        if type(now) not in (int,float) or not math.isfinite(now):
            self.failed_since=None;self.last_tick=None
            raise Refused('finite monotonic clock required')
        if self.last_tick is None or now<self.last_tick or now-self.last_tick>7.5:
            self.failed_since=None
        self.last_tick=now
        if (self.poisoned or self.state['phase'] not in ('converging','publishing')
                or self.io.hub_is_authoritative() is not True):
            self.failed_since=None
            return
        if (not isinstance(observation,dict) or observation.get('worker')!=self.state['worker']
                or type(observation.get('generation')) is not int
                or observation['generation']!=self.state['generation']
                or observation.get('report_verified') is not True
                or observation.get('gateway_ok') is not True
                or observation.get('worker_healthy') is not False):
            self.failed_since=None
            return
        if self.failed_since is None:self.failed_since=now
        if now-self.failed_since<self.failure_seconds:return
        candidate=next(w for w in self.workers if w!=self.state['worker'])
        if (observation.get('standby')!=candidate or observation.get('standby_ready') is not True
                or observation.get('configuration_sha256')!=self.state['configuration_sha256']
                or observation.get('products_sha256')!=self.state['products_sha256']):
            raise Refused('standby configuration/products readiness not established')
        self.handover(candidate,self.state['configuration_sha256'],self.state['products_sha256'])
