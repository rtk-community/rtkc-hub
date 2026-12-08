"""Sanitized, read-only dashboard projection; no serving or promotion authority.

Use a dedicated private report directory, not the controller's state directory.
The controller owner calls publish after its observation cycle. No background
process or network request is started by this module.
"""
import math
import re
import time
from state import StateStore
from controller import Refused


def identity(value):
    if not isinstance(value,str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',value):
        raise Refused('report identity refused')
    return value


class Reporter:
    def __init__(self,directory,clock=time.time):
        self.store=StateStore(directory)
        self.clock=clock
        self.transitions=None # last transitions.json written by this reporter

    @staticmethod
    def transition(t):
        """Sanitized copy of one controller transition (kind, origin, start, end, result), or None:
        a malformed record is left out, it never stops the report."""
        if not isinstance(t,dict):return None
        stamps=[t.get('started_unix_ms'),t.get('ended_unix_ms')]
        if (t.get('kind') not in ('promote','rejoin') or t.get('origin') not in ('operator','automatic')
                or t.get('result') not in ('ok','failed')
                or any(v is not None and (type(v) is not int or not 0<=v<2**53) for v in stamps)
                or type(t.get('generation')) is not int or not 0<=t['generation']<2**53):
            return None
        return dict(kind=t['kind'],origin=t['origin'],started_unix_ms=stamps[0],ended_unix_ms=stamps[1],
            result=t['result'],generation=t['generation'])

    def publish_transitions(self,controller):
        """transitions.json beside the report (read by the C hub; the Rust hub ignores it).
        Written only when it changes."""
        value=dict(schema=1,node=identity(controller.node),
            transitions=[x for x in map(self.transition,controller.state.get('transitions',[])[-20:]) if x])
        if value!=self.transitions:
            self.store.save(value,name='transitions.json')
            self.transitions=value

    def publish(self,controller,observation,compute=None):
        status=controller.status(observation)
        now=self.clock()
        if type(now) not in (int,float) or not math.isfinite(now) or now<0:
            raise Refused('report clock unavailable')
        phase='unconfigured';generation=0;worker=None
        if compute is not None:
            phase='blocked' if compute.poisoned else compute.state['phase']
            generation=compute.state['generation'];worker=compute.state['worker']
            if worker is not None:worker=identity(worker)
        if phase not in ('idle','preparing','converging','publishing','blocked','unconfigured'):
            raise Refused('report compute phase refused')
        if status['role'] not in ('standby','active','blocked','promoting','joining','unconfigured'):
            raise Refused('report Hub role refused')
        if any(type(v) is not int or not 0<=v<2**64 for v in (generation,status['generation'])):
            raise Refused('report generation refused')
        peer=observation.get('peer_healthy')
        report=dict(schema=1,observed_unix_ms=int(now*1000),node=identity(controller.node),
            hub=dict(role=status['role'],generation=status['generation'],
                authority_revoked=controller.poisoned,peer_healthy=peer if type(peer) is bool else None,
                replication_lag_seconds=status['replication_lag_seconds']),
            ginan=dict(phase=phase,generation=generation,worker=worker))
        self.store.save(report)
        self.publish_transitions(controller)
        return report

    def close(self):self.store.close()
    def __enter__(self):return self
    def __exit__(self,*args):self.close()
