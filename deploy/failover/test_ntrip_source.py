import base64
import socket
import threading
import time
import unittest
import test_output_ingress as fixtures
import test_ntrip_sink as caster_fixture
from controller import Refused
from ntrip_source import NtripSource


class Source(unittest.TestCase):
    @classmethod
    def setUpClass(cls):fixtures.Ingress.setUpClass()
    @classmethod
    def tearDownClass(cls):fixtures.Ingress.tearDownClass()
    def setUp(self):
        self.fixture=fixtures.Ingress()
        self.fixture.setUp()
        self.server=NtripSource(('127.0.0.1',0),'OUT','worker','fixture-password-only',self.fixture.output_client)
        self.thread=threading.Thread(target=self.server.serve_forever,daemon=True);self.thread.start()
    def tearDown(self):
        self.server.shutdown();self.server.server_close();self.thread.join()
        self.fixture.tearDown()
    def connect(self, password='fixture-password-only',extra=b''):
        conn=socket.create_connection(self.server.server_address,timeout=2)
        auth=base64.b64encode(('worker:'+password).encode())
        conn.sendall(b'POST /OUT HTTP/1.1\r\nHost: local\r\nAuthorization: Basic '+auth+b'\r\nTransfer-Encoding: chunked\r\n'+extra+b'\r\n')
        response=b''
        try:
            while b'\r\n\r\n' not in response:
                chunk = conn.recv(4096)
                if not chunk:
                    self.fail("NTRIP source closed before sending a complete response")
                response += chunk
        except BaseException:
            conn.close()
            raise
        return conn,response
    def test_real_ntrip_chunked_to_authenticated_tls_exact_bytes(self):
        conn,response=self.connect()
        with conn:
            self.assertTrue(response.startswith(b'HTTP/1.1 200'))
            payload=bytes(range(256))*40
            conn.sendall(f'{len(payload):x}\r\n'.encode()+payload+b'\r\n')
            self.assertEqual(self.fixture.exact(self.fixture.reader,len(payload)),payload)
            conn.sendall(b'0\r\n\r\n')
            self.assertEqual(self.fixture.reader.recv(1),b'')
    def assert_rejected_without_dial(self, password='fixture-password-only', extra=b''):
        conn, response = self.connect(password, extra)
        with conn:
            self.assertTrue(response.startswith(b'HTTP/1.1 400'))
        self.assertEqual(self.fixture.server.metrics['success'], 0)
        self.assertEqual(self.fixture.sinks.qsize(), 1)

    def test_bad_auth_never_dials_output(self):
        self.assert_rejected_without_dial(password='wrong-password')

    def test_conflicting_framing_never_dials_output(self):
        self.assert_rejected_without_dial(extra=b'Content-Length: 1\r\n')

    def test_malformed_chunk_is_not_forwarded(self):
        conn,response=self.connect()
        with conn:
            self.assertTrue(response.startswith(b'HTTP/1.1 200'))
            conn.sendall(b'3\r\nabcXX')
            self.assertEqual(self.fixture.reader.recv(1),b'')
    def test_nonlocal_binding_is_refused(self):
        with self.assertRaises(Refused):
            NtripSource(('0.0.0.0',0),'OUT','worker','fixture-password-only',self.fixture.output_client)

    def test_sparse_source_keeps_session_only_with_renewed_authority(self):
        conn,response=self.connect()
        with conn:
            self.assertTrue(response.startswith(b'HTTP/1.1 200'))
            start=time.monotonic()
            while time.monotonic()-start<6:
                self.fixture.gate.renew('worker',1,True)
                time.sleep(.2)
            conn.sendall(b'3\r\nSSR\r\n')
            self.assertEqual(self.fixture.exact(self.fixture.reader,3),b'SSR')
            self.fixture.gate.deny()
            conn.sendall(b'3\r\nold\r\n')
            self.assertEqual(self.fixture.reader.recv(1),b'')

    def test_source_to_tls_gate_to_ntrip_destination_end_to_end(self):
        caster=caster_fixture.Destination()
        caster.setUp()
        try:
            self.fixture.sinks.get_nowait().close()
            self.fixture.sinks.put_nowait(caster.connect())
            conn,response=self.connect()
            with conn:
                self.assertTrue(response.startswith(b'HTTP/1.1 200'))
                conn.sendall(b'6\r\nSSR123\r\n0\r\n\r\n')
                self.assertTrue(caster.done.wait(3))
                self.assertEqual(bytes(caster.received),b'6\r\nSSR123\r\n')
                self.assertEqual(self.fixture.server.metrics['success'],1)
        finally:caster.tearDown()


if __name__=='__main__':unittest.main()
