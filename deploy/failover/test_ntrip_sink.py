import socketserver
import ssl
import threading
import unittest
import test_health_protocol as fixtures
from controller import Refused
from ntrip_sink import NtripSink
from output_gate import OutputGate


class Destination(unittest.TestCase):
    @classmethod
    def setUpClass(cls):fixtures.TLSHealth.setUpClass()
    @classmethod
    def tearDownClass(cls):fixtures.TLSHealth.tearDownClass()
    def setUp(self):
        root=fixtures.TLSHealth.root
        self.ca=str(root/'trusted.pem')
        self.context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(self.ca,str(root/'trusted.key'))
        self.response=b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n'
        self.received=bytearray();self.request_header=b'';self.done=threading.Event()
        owner=self
        class Handler(socketserver.BaseRequestHandler):
            def handle(self):
                try:
                    self.request.settimeout(3)
                    with owner.context.wrap_socket(self.request,server_side=True) as stream:
                        request=bytearray()
                        while not request.endswith(b'\r\n\r\n'):
                            part=stream.recv(1)
                            if not part:return
                            request.extend(part)
                        owner.request_header=bytes(request)
                        stream.sendall(owner.response)
                        while True:
                            part=stream.recv(8192)
                            if not part:break
                            owner.received.extend(part)
                except OSError:pass
                finally:owner.done.set()
        self.server=socketserver.ThreadingTCPServer(('127.0.0.1',0),Handler)
        self.thread=threading.Thread(target=self.server.serve_forever,daemon=True);self.thread.start()
    def tearDown(self):
        self.server.shutdown();self.server.server_close();self.thread.join()
    def connect(self):return NtripSink.connect('127.0.0.1',self.server.server_address[1],self.ca,'SSR','gate','fixture-caster-secret')
    def test_gate_sends_chunked_even_when_status_contains_legacy_ok(self):
        with OutputGate() as gate:
            gate.grant('worker',1,True)
            sink=self.connect();token=gate.open('worker',1,sink)
            gate.forward(token,'worker',1,b'abc')
            gate.forward(token,'worker',1,b'defg')
            gate.deny()
        self.assertTrue(self.done.wait(3))
        self.assertIn(b'Transfer-Encoding: chunked\r\n',self.request_header)
        self.assertEqual(bytes(self.received),b'3\r\nabc\r\n4\r\ndefg\r\n')
    def test_non200_or_legacy_icy_does_not_upload_payload(self):
        self.response=b'ICY 200 OK\r\n\r\n'
        with self.assertRaises(Refused):self.connect()
        self.assertTrue(self.done.wait(3));self.assertEqual(self.received,b'')
    def test_unknown_response_body_is_refused(self):
        self.response=b'HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n'
        with self.assertRaises(Refused):self.connect()
        self.assertTrue(self.done.wait(3));self.assertEqual(self.received,b'')


if __name__=='__main__':unittest.main()
