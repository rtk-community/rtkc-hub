"""Single-owner compute monitoring and publication loop; no implicit cold start.

Evidence collection and adapter operations must have their own deadlines. The
output gate checks lease expiry on every write independently of this loop.
"""
import math
import time
from controller import Refused


class ComputeService:
    def __init__(self, controller, monitor, publishing, evidence, clock=time.monotonic):
        if controller.io is not publishing or monitor.controller is not controller:
            raise Refused('one compute controller and publication owner required')
        self.controller, self.monitor, self.publishing = controller, monitor, publishing
        self.evidence, self.clock = evidence, clock

    def step(self):
        c, p = self.controller, self.publishing
        p.supervise()
        if p.hub_is_authoritative() is not True:
            return 'not_authoritative'
        self.monitor.step()
        if c.poisoned or c.state['phase'] not in ('converging', 'publishing'):
            return 'inactive'
        snapshot = dict(c.state)
        start = self.clock()
        try:
            evidence = self.evidence(snapshot)
            end = self.clock()
            if (any(type(t) not in (int, float) or not math.isfinite(t) for t in (start, end))
                    or not 0 <= end-start <= 2 or c.state != snapshot):
                raise Refused('compute evidence collection expired or job changed')
            if evidence is None:
                # A missing qualification must not leave a reported publishing state.
                if c.state['phase'] == 'publishing':
                    c.poisoned = True
                    p.deny_outputs()
                    c._record('converging', 'product_requalification_required')
                    c.poisoned = False
                return 'qualification_pending'
            if c.state['phase'] == 'converging':
                c.admit(evidence)
            else:
                p.renew(c, evidence)
            return 'publishing'
        except BaseException:
            c.poisoned = True
            p.gate.deny()
            # Never issue remote withdrawal after losing Hub authority.
            try:
                if p.hub_is_authoritative() is True: p.deny_outputs()
            finally:
                c._record('blocked', 'compute_publication_failed')
            raise

    def run(self, stop):
        next_cycle, previous = None, None
        try:
            while not stop.is_set():
                now = self.clock()
                if (type(now) not in (int, float) or not math.isfinite(now)
                        or (previous is not None and now < previous)):
                    raise Refused('compute loop clock unavailable')
                self.publishing.supervise()
                if next_cycle is None or now >= next_cycle:
                    self.step()
                    # Renewal does not reuse the old evidence: collect again next cycle.
                    next_cycle = self.clock()+2
                previous = now
                stop.wait(.2)
        finally:
            # Always close owned sessions, even if external withdrawal/status fails.
            self.publishing.gate.deny()
            c = self.controller
            if c.state['phase'] == 'publishing':
                c.poisoned = True
                try:
                    if self.publishing.hub_is_authoritative() is True:
                        self.publishing.deny_outputs()
                finally:
                    c._record('blocked', 'compute_service_stopped')
