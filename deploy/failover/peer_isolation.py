"""Bind independent isolation readback to an exact peer and promotion nonce."""
import re

from controller import Refused


class PeerIsolation:
    def __init__(self, peer, target, isolate, observe):
        if not peer or not target:
            raise Refused("registered peer and isolation target required")
        self.peer, self.target = peer, target
        self.isolate, self.observe = isolate, observe
        self.intent = None

    def fence(self, peer, nonce):
        if (peer != self.peer or not isinstance(nonce, str)
                or not re.fullmatch(r"[a-f0-9]{64}", nonce)):
            raise Refused("invalid peer isolation request")
        self.intent = None
        if self.isolate(self.target) is not True:
            raise Refused("independent isolation command unconfirmed")
        self.intent = nonce
        if not self.verify_fence(peer, nonce):
            self.intent = None
            raise Refused("independent isolation readback failed")
        return {"peer": peer, "nonce": nonce, "isolated": True}

    def verify_fence(self, peer, nonce):
        if peer != self.peer or self.intent is None or nonce != self.intent:
            return False
        return self.observe(self.target) == {"target": self.target, "state": "isolated"}
