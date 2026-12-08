import json
import queue
import socket
import ssl
import threading
import time
import unittest
import test_health_protocol as fixtures
from health_protocol import canonical, envelope
from output_gate import OutputGate
from output_ingress import OutputIngress
from output_client import OutputClient
from controller import Refused


class Ingress(unittest.TestCase):
    @classmethod
    def setUpClass(cls): fixtures.TLSHealth.setUpClass()
    @classmethod
    def tearDownClass(cls): fixtures.TLSHealth.tearDownClass()
    def setUp(self):
        root = fixtures.TLSHealth.root
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(str(root/'trusted.pem'), str(root/'trusted.key'))
        self.client = ssl.create_default_context(cafile=str(root/'trusted.pem'))
        self.gate = OutputGate()
        self.gate.grant('worker', 1, True)
        self.sinks = queue.Queue(maxsize=2)
        self.source, self.reader = socket.socketpair()
        self.reader.settimeout(2)
        self.sinks.put_nowait(self.source)
        self.key = b'o'*32
        self.server = OutputIngress(('127.0.0.1', 0), context, self.gate, {'worker': self.key}, self.sinks)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
    def tearDown(self):
        self.gate.close()
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.source.close()
        self.reader.close()
    def frame(self, stream, data): stream.sendall(len(data).to_bytes(4, 'big')+data)
    def exact(self, stream, size):
        data = b''
        while len(data)<size:
            part = stream.recv(size-len(data))
            if not part: raise EOFError()
            data += part
        return data
    def connect(self):
        stream = self.client.wrap_socket(socket.create_connection(self.server.server_address, timeout=2), server_hostname='127.0.0.1')
        size = int.from_bytes(self.exact(stream, 4), 'big')
        challenge = json.loads(self.exact(stream, size))
        return stream, challenge['nonce']
    def login(self, stream, nonce, generation=1, key=None):
        message = envelope(key or self.key, b'output-session-v1', dict(schema=1, worker='worker', generation=generation, nonce=nonce))
        self.frame(stream, canonical(message))
    def test_tls_authenticated_bytes_and_live_revoke(self):
        stream, nonce = self.connect()
        with stream:
            self.login(stream, nonce)
            self.assertEqual(self.exact(stream, 3), b'OK\n')
            self.frame(stream, b'fixture GNSS bytes')
            self.assertEqual(self.reader.recv(100), b'fixture GNSS bytes')
            self.gate.deny()
            self.assertEqual(self.reader.recv(1), b'')
            self.frame(stream, b'old')
            self.assertEqual(stream.recv(1), b'')
    def test_wrong_key_or_generation_cannot_consume_destination(self):
        for generation, key in ((1, b'x'*32), (2, self.key)):
            stream, nonce = self.connect()
            with stream:
                self.login(stream, nonce, generation, key)
                self.assertEqual(stream.recv(1), b'')
            self.assertEqual(self.sinks.qsize(), 1)
    def test_old_challenge_replay_refused(self):
        stream, old_nonce = self.connect()
        stream.close()
        stream, nonce = self.connect()
        with stream:
            self.assertNotEqual(nonce, old_nonce)
            self.login(stream, old_nonce)
            self.assertEqual(stream.recv(1), b'')
        self.assertEqual(self.sinks.qsize(), 1)
    def test_oversized_chunk_closes_session_without_forwarding(self):
        stream, nonce = self.connect()
        with stream:
            self.login(stream, nonce)
            self.assertEqual(self.exact(stream, 3), b'OK\n')
            stream.sendall((4097).to_bytes(4, 'big'))
            self.assertEqual(stream.recv(1), b'')
            self.assertEqual(self.reader.recv(1), b'')

    def output_client(self, key=None, ca=None):
        return OutputClient('127.0.0.1', self.server.server_address[1],
            ca or str(fixtures.TLSHealth.root/'trusted.pem'), 'worker', 1, key or self.key)

    def test_worker_client_delivers_and_cannot_implicitly_reconnect(self):
        client = self.output_client()
        with client:
            client.send(b'client fixture')
            self.assertEqual(self.reader.recv(100), b'client fixture')
            with self.assertRaises(Refused): client.send(b'x'*4097)
        with self.assertRaises(Refused): client.connect()

    def test_worker_client_bad_key_and_expired_session_refused(self):
        with self.assertRaises(Refused): self.output_client(b'x'*32).connect()
        self.assertEqual(self.sinks.qsize(), 1)
        with self.output_client() as client:
            client.deadline = 0
            with self.assertRaises(Refused): client.send(b'expired')
            self.assertIsNone(client.stream)

    def test_same_tls_session_crosses_old_five_second_limit_with_renewal(self):
        with self.output_client() as client:
            start = time.monotonic()
            index = 0
            while time.monotonic()-start < 6:
                self.gate.renew('worker',1,True)
                payload=f'frame-{index:04d}'.encode()
                client.send(payload)
                self.assertEqual(self.exact(self.reader,len(payload)),payload)
                index+=1
                time.sleep(.2)
            self.assertGreaterEqual(index,25)
            self.assertEqual(self.server.metrics['success'],1)
            self.assertEqual(self.sinks.qsize(),0)

    def test_replaced_worker_key_closes_existing_session_before_forwarding(self):
        with self.output_client() as client:
            self.server.keys['worker']=b'n'*32
            client.send(b'revoked')
            self.assertEqual(self.reader.recv(1),b'')


if __name__ == '__main__': unittest.main()
