"""Bind Ginan controller admission to the owned output gate, never raw NTRIP.

The delegated product verifier remains independent and must enforce product
provenance/completeness/freshness. No score-based or TEST_ONLY bypass is added.
"""
import math
import time
from controller import Refused


class PublishingAdapter:
    def __init__(self, deployment, gate, clock=time.monotonic):
        self.deployment, self.gate, self.clock = deployment, gate, clock
        self.verified = None

    def __getattr__(self, name): return getattr(self.deployment, name)

    def deny_outputs(self):
        self.verified = None
        self.gate.deny()  # Local sessions close even if the external withdrawal fails.
        return self.deployment.deny_outputs()

    def verify_products(self, evidence):
        self.verified = None
        start = self.clock()
        result = self.deployment.verify_products(evidence)
        end = self.clock()
        if (result is not True or not isinstance(evidence, dict)
                or any(type(x) not in (int, float) or not math.isfinite(x) for x in (start,end))
                or not 0 <= end-start <= 5):
            return False
        self.verified = (dict(evidence), start)
        return True

    def allow_outputs(self, worker, generation, *, renewal=False):
        verified, self.verified = self.verified, None
        try:
            if verified is None: raise Refused('fresh independent product verification required')
            evidence, start = verified
            if (evidence.get('worker') != worker or type(evidence.get('generation')) is not int
                    or evidence['generation'] != generation):
                raise Refused('verified output identity changed')
            authority = self.deployment.hub_is_authoritative()
            now = self.clock()
            if (type(now) not in (int, float) or not math.isfinite(now)
                    or not 0 <= now-start < 5):
                raise Refused('product admission expired')
            # Lease cannot outlive the original verification freshness budget.
            action = self.gate.renew if renewal else self.gate.grant
            action(worker, generation, authority, lease_seconds=5-(now-start))
        except BaseException:
            self.gate.deny()
            raise
        # Do not invoke deployment.allow_outputs: there must be no parallel ungated route.

    def renew(self, controller, evidence):
        try:
            state = controller.state
            if (not isinstance(evidence, dict)
                    or any(evidence.get(k) != state.get(k) for k in
                           ('worker','generation','configuration_sha256','products_sha256'))
                    or not controller.accepts(evidence.get('worker'), evidence.get('generation'))
                    or self.verify_products(evidence) is not True
                    or not controller.accepts(evidence['worker'], evidence['generation'])):
                raise Refused('current independently verified publication required')
            self.allow_outputs(evidence['worker'], evidence['generation'], renewal=True)
        except BaseException:
            self.verified = None
            self.gate.deny()
            raise

    def supervise(self):
        try:
            if self.deployment.hub_is_authoritative() is not True: self.gate.deny()
            self.gate.expire()
        except BaseException:
            self.gate.deny()
            raise
