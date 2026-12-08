import socket
import unittest
from controller import Refused
from output_gate import OutputGate


class Gate(unittest.TestCase):
    def setUp(self):
        self.now = 0
        self.gate = OutputGate(lambda: self.now)
        self.sockets = []
    def tearDown(self):
        self.gate.close()
        for stream in self.sockets: stream.close()
    def pair(self):
        a, b = socket.socketpair()
        b.settimeout(1)
        self.sockets.extend((a, b))
        return a, b
    def test_real_bytes_and_revocation_close_already_open_session(self):
        self.gate.grant('a', 1, True)
        source, reader = self.pair()
        token = self.gate.open('a', 1, source)
        self.gate.forward(token, 'a', 1, b'fixture')
        self.assertEqual(reader.recv(20), b'fixture')
        self.gate.deny()
        self.assertEqual(reader.recv(20), b'')
        with self.assertRaises(Refused): self.gate.forward(token, 'a', 1, b'old')
    def test_generation_and_renewal_invalidate_existing_tokens(self):
        self.gate.grant('a', 1, True)
        source, reader = self.pair()
        token = self.gate.open('a', 1, source)
        self.gate.grant('b', 2, True)
        self.assertEqual(reader.recv(1), b'')
        with self.assertRaises(Refused): self.gate.forward(token, 'a', 1, b'old')
        with self.assertRaises(Refused): self.gate.forward(token, 'b', 2, b'forged')
    def test_expiry_and_clock_regression_deny_idle_sessions(self):
        for moment in (5, -1, float('nan')):
            self.now = 0
            self.gate = OutputGate(lambda: self.now)
            self.gate.grant('a', 1, True)
            source, reader = self.pair()
            self.gate.open('a', 1, source)
            self.now = moment
            try: self.gate.expire()
            except Refused: pass
            self.assertEqual(reader.recv(1), b'')
            self.assertIsNone(self.gate.current)
    def test_false_authority_boolean_generation_and_unknown_session_refused(self):
        for args in [('a', 1, 1), ('a', True, True), ('a', 1, False)]:
            with self.assertRaises(Refused): self.gate.grant(*args)
        self.gate.grant('a', 1, True)
        with self.assertRaises(Refused): self.gate.forward('missing', 'a', 1, b'x')
    def test_closed_sink_revokes_all_without_retry(self):
        self.gate.grant('a', 1, True)
        source, reader = self.pair()
        token = self.gate.open('a', 1, source)
        reader.close()
        with self.assertRaises(Refused): self.gate.forward(token, 'a', 1, b'x')
        self.assertIsNone(self.gate.current)
        self.assertEqual(self.gate.sessions, {})
    def test_session_and_payload_budgets(self):
        self.gate.grant('a', 1, True)
        tokens = []
        for _ in range(8):
            source, _ = self.pair()
            tokens.append(self.gate.open('a', 1, source))
        source, _ = self.pair()
        with self.assertRaises(Refused): self.gate.open('a', 1, source)
        with self.assertRaises(Refused): self.gate.forward(tokens[0], 'a', 1, b'x'*4097)

    def test_renewal_cannot_revive_expired_or_changed_generation(self):
        for now, worker, generation, authority in ((5,'a',1,True),(2,'b',2,True),(2,'a',1,False)):
            self.gate.close()
            self.now=0
            self.gate=OutputGate(lambda:self.now)
            self.gate.grant('a',1,True)
            source, reader=self.pair()
            self.gate.open('a',1,source)
            self.now=now
            with self.assertRaises(Refused):self.gate.renew(worker,generation,authority)
            self.assertEqual(reader.recv(1),b'')
            self.assertIsNone(self.gate.current)


if __name__ == '__main__': unittest.main()
