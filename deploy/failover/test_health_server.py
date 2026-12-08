import socket
import ssl
import threading
import time
import unittest
import test_health_protocol as fixtures
from health_protocol import HealthCollector,HealthHTTPS,canonical,envelope
from health_server import HealthServer


class BoundedHealth(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        fixtures.TLSHealth.setUpClass()

    @classmethod
    def tearDownClass(cls):
        fixtures.TLSHealth.tearDownClass()

    def setUp(self):
        f=fixtures.TLSHealth
        self.context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(str(f.root/'trusted.pem'),str(f.root/'trusted.key'))
        self.server=HealthServer(('127.0.0.1',0),self.context,f.responder,connections=2,deadline_seconds=.5)
        self.thread=threading.Thread(target=self.server.serve_forever,daemon=True);self.thread.start()
        self.client_context=ssl.create_default_context(cafile=str(f.root/'trusted.pem'))

    def tearDown(self):
        self.server.shutdown();self.server.server_close();self.thread.join()

    def connect(self):
        raw=socket.create_connection(self.server.server_address,timeout=2)
        return self.client_context.wrap_socket(raw,server_hostname='127.0.0.1')

    def test_authenticated_request_through_bounded_endpoint(self):
        f=fixtures.TLSHealth
        transport=HealthHTTPS('127.0.0.1',self.server.server_address[1],str(f.root/'trusted.pem'))
        result=HealthCollector('worker',1,f.key,transport.probe).probe()
        self.assertTrue(result['report_verified'])
        self.assertEqual(self.server.metrics['success'],1)

    def test_invalid_framing_and_other_routes_are_refused(self):
        for request in (
            b'GET /v1/health/challenge HTTP/1.1\r\nHost: local\r\n\r\n',
            b'POST /v1/start HTTP/1.1\r\nHost: local\r\n\r\n',
            b'POST /v1/health/challenge HTTP/1.1\r\nHost: local\r\nContent-Length: 8193\r\nContent-Type: application/json\r\n\r\n',
            b'POST /v1/health/challenge HTTP/1.1\r\nHost: local\r\nContent-Length: 2\r\nContent-Length: 2\r\nContent-Type: application/json\r\n\r\n{}',
            b'POST /v1/health/challenge HTTP/1.1\r\nHost: local\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\nContent-Type: application/json\r\n\r\n{}'):
            with self.subTest(request=request[:40]),self.connect() as conn:
                conn.sendall(request);response=conn.recv(4096)
                self.assertTrue(response.startswith(b'HTTP/1.1 400'))
                self.assertNotIn(b'payload',response)
        self.assertEqual(self.server.metrics['success'],0)

    def test_total_request_deadline_rejects_slow_headers(self):
        with self.connect() as conn:
            conn.sendall(b'POST /v1/health/challenge HTTP/1.1\r\n')
            started=time.monotonic()
            response=conn.recv(4096)
            self.assertLess(time.monotonic()-started,1.5)
            self.assertTrue(not response or response.startswith(b'HTTP/1.1 400'))

    def test_concurrency_is_bounded_before_tls_handshake(self):
        connections=[]
        try:
            for _ in range(6):connections.append(socket.create_connection(self.server.server_address,timeout=1))
            deadline=time.monotonic()+1
            while self.server.metrics['refused_busy']==0 and time.monotonic()<deadline:time.sleep(.01)
            self.assertGreater(self.server.metrics['refused_busy'],0)
            self.assertLessEqual(self.server.metrics['accepted'],2)
        finally:
            for conn in connections:conn.close()

    def test_oversized_header_and_unknown_envelope_refused(self):
        for request in (b'X'*8193,b'POST /v1/health/challenge HTTP/1.1\r\nHost: local\r\nContent-Length: 2\r\nContent-Type: application/json\r\n\r\n{}'):
            with self.connect() as conn:
                conn.sendall(request)
                self.assertTrue(conn.recv(4096).startswith(b'HTTP/1.1 400'))

    def test_blocked_snapshot_cannot_hold_socket_or_spawn_unbounded_observers(self):
        release=threading.Event()
        original=self.server.responder
        class Slow:
            def respond(self,message):
                release.wait(3)
                return original.respond(message)
        self.server.responder=Slow()
        raw=canonical(envelope(fixtures.TLSHealth.key,b'health-request-v1',
            dict(schema=1,worker='worker',generation=1,nonce='a'*64)))
        request=b'POST /v1/health/challenge HTTP/1.1\r\nHost: local\r\nContent-Type: application/json\r\nContent-Length: '+str(len(raw)).encode()+b'\r\n\r\n'+raw
        try:
            for _ in range(3):
                with self.connect() as conn:
                    started=time.monotonic();conn.sendall(request)
                    self.assertTrue(conn.recv(4096).startswith(b'HTTP/1.1 400'))
                    self.assertLess(time.monotonic()-started,1)
            self.assertFalse(self.server.observers.acquire(blocking=False))
        finally:release.set()


if __name__=='__main__':unittest.main()
