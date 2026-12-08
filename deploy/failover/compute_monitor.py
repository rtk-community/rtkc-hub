"""Join fresh signed health reports to the cold-handover controller.

The standby endpoint must inspect a PREPARED deployment for the next generation,
not start a second Ginan engine. A missing report is never a verified stop proof.
This synchronous step must have one owner; transport calls must be bounded.
"""
import math
import time
from controller import Refused


class ComputeMonitor:
    def __init__(self, controller, collector, gateway_check, monotonic=time.monotonic):
        self.controller = controller
        self.collector = collector  # factory(worker, generation) -> HealthCollector
        self.gateway_check = gateway_check
        self.clock = monotonic

    def step(self):
        c = self.controller
        s = dict(c.state)
        if c.poisoned or s['phase'] not in ('converging', 'publishing'):
            c.tick(None)
            return 'inactive'
        if c.io.hub_is_authoritative() is not True:
            c.tick(None)
            return 'not_authoritative'
        start = self.clock()
        try:
            active = self.collector(s['worker'], s['generation']).probe()
            if active.get('healthy') is not False:
                c.tick(None)
                return 'no_verified_failure'
            standby = next(w for w in c.workers if w != s['worker'])
            prepared = self.collector(standby, s['generation'] + 1).probe()
            gateway = self.gateway_check()
            end = self.clock()
            if (any(type(t) not in (int, float) or not math.isfinite(t) for t in (start, end))
                    or not 0 <= end - start <= 5):
                raise Refused('combined observation expired')
            # Collection may yield control: never attach reports to a changed job.
            if dict(c.state) != s:
                raise Refused('job changed during collection')
            for report, worker, generation in (
                    (active, s['worker'], s['generation']),
                    (prepared, standby, s['generation'] + 1)):
                if (report.get('report_verified') is not True
                        or report.get('worker') != worker
                        or type(report.get('generation')) is not int
                        or report['generation'] != generation
                        or any(report.get(k) != s[k] for k in
                               ('configuration_sha256', 'products_sha256'))):
                    raise Refused('observation job mismatch')
            if prepared.get('healthy') is not True or prepared.get('ready') is not True or gateway is not True:
                raise Refused('prepared standby or gateway unavailable')
        except Exception:
            # Do not leak remote errors or carry an old failure window forward.
            c.tick(None)
            return 'observation_refused'
        c.tick(dict(worker=s['worker'], generation=s['generation'], report_verified=True,
                    gateway_ok=True, worker_healthy=False, standby=standby, standby_ready=True,
                    configuration_sha256=s['configuration_sha256'], products_sha256=s['products_sha256']))
        return 'handover_started' if c.state['generation'] != s['generation'] else 'failure_window'
