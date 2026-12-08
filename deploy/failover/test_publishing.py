import socket
import unittest
from controller import Refused
from ginan_controller import GinanController
from output_gate import OutputGate
from publishing import PublishingAdapter
from test_ginan_controller import Store


class Deployment:
    def __init__(self): self.authority=True; self.valid=True; self.failed_withdraw=False
    def hub_is_authoritative(self): return self.authority
    def deny_outputs(self):
        if self.failed_withdraw: raise Refused('fixture withdrawal failure')
    def start_cold(self, *args): pass
    def verify_products(self, evidence): return self.valid
    def allow_outputs(self, *args): raise AssertionError('ungated route must never open')


class Publication(unittest.TestCase):
    def setUp(self):
        self.now=0
        self.gate=OutputGate(lambda:self.now)
        self.deployment=Deployment()
        self.adapter=PublishingAdapter(self.deployment,self.gate,lambda:self.now)
        self.controller=GinanController(['a','b'],Store(),self.adapter)
        self.controller.handover('a','a'*64,'b'*64)
        self.evidence={k:self.controller.state[k] for k in
            ('worker','generation','configuration_sha256','products_sha256')}
    def tearDown(self): self.gate.close()
    def test_controller_admission_opens_only_gate_with_matching_evidence(self):
        self.assertIsNone(self.gate.current)
        self.controller.admit(self.evidence)
        self.assertTrue(self.controller.accepts('a',1))
        self.assertEqual(self.gate.current,('a',1,5))
        with self.assertRaises(Refused):self.adapter.allow_outputs('a',1)
        self.assertIsNone(self.gate.current)
    def test_failed_product_verifier_never_opens_output(self):
        self.deployment.valid=False
        with self.assertRaises(Refused):self.controller.admit(self.evidence)
        self.assertIsNone(self.gate.current)
    def test_renewal_reverifies_and_preserves_only_current_session(self):
        self.controller.admit(self.evidence)
        source,reader=socket.socketpair()
        try:
            token=self.gate.open('a',1,source)
            self.now=2
            self.adapter.renew(self.controller,self.evidence)
            reader.settimeout(1)
            self.gate.forward(token,'a',1,b'continued')
            self.assertEqual(reader.recv(9),b'continued')
            self.assertEqual(self.gate.current,('a',1,7))
            self.deployment.valid=False
            with self.assertRaises(Refused):self.adapter.renew(self.controller,self.evidence)
            self.assertIsNone(self.gate.current)
        finally:source.close();reader.close()
    def test_lost_authority_or_external_withdrawal_failure_closes_gate(self):
        self.controller.admit(self.evidence)
        self.deployment.authority=False
        self.adapter.supervise()
        self.assertIsNone(self.gate.current)
        self.deployment.failed_withdraw=True
        with self.assertRaises(Refused):self.adapter.deny_outputs()
        self.assertIsNone(self.gate.current)
    def test_slow_or_mismatched_verification_cannot_grant(self):
        self.adapter.verify_products(self.evidence)
        self.now=5
        with self.assertRaises(Refused):self.adapter.allow_outputs('a',1)
        self.adapter.verify_products(self.evidence)
        with self.assertRaises(Refused):self.adapter.allow_outputs('b',2)
        self.assertIsNone(self.gate.current)


if __name__=='__main__':unittest.main()
