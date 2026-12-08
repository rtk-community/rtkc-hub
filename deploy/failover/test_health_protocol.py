import copy
import json
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
from pathlib import Path
import ssl
import subprocess
import tempfile
import threading
import unittest
from controller import Refused
from health_protocol import HealthCollector,HealthResponder,HealthHTTPS,envelope


class Health(unittest.TestCase):
    def setUp(self):
        self.key=b'k'*32;self.time=0
        self.snapshot=dict(worker='pacific',generation=2,healthy=True,ready=True,
            configuration_sha256='a'*64,products_sha256='b'*64)
        self.server=HealthResponder('pacific',self.key,lambda:copy.deepcopy(self.snapshot))
        self.client=HealthCollector('pacific',2,self.key,self.server.respond,lambda:self.time)

    def test_fresh_authenticated_identity_returned_without_secret(self):
        result=self.client.probe()
        self.assertTrue(result['report_verified'])
        self.assertEqual(result['worker'],'pacific')
        self.assertNotIn('mac',result);self.assertNotIn('nonce',result)

    def test_signed_unhealthy_process_is_not_network_failure(self):
        self.snapshot['healthy']=False
        self.assertFalse(self.client.probe()['healthy'])
        def unavailable(q):raise OSError('unreachable')
        self.client.request=unavailable
        with self.assertRaises(OSError):self.client.probe()

    def test_replay_cannot_answer_fresh_challenge(self):
        captured=[]
        def capture(q):
            r=self.server.respond(q);captured.append(r);return r
        self.client.request=capture;self.client.probe()
        self.client.request=lambda q:captured[0]
        with self.assertRaises(Refused):self.client.probe()

    def test_wrong_worker_generation_key_or_payload_is_refused(self):
        for field,value in [('worker','europe'),('generation',1),('healthy','yes'),('configuration_sha256','x')]:
            original=self.snapshot.copy();self.snapshot[field]=value
            with self.subTest(field=field),self.assertRaises(Refused):self.client.probe()
            self.snapshot=original
        self.client.key=b'x'*32
        with self.assertRaises(Refused):self.client.probe()

    def test_delayed_response_and_clock_regression_refused(self):
        for delta in (5.001,-1,float('nan')):
            self.time=0
            def delay(q):
                response=self.server.respond(q);self.time=delta;return response
            self.client.request=delay
            with self.subTest(delta=delta),self.assertRaises(Refused):self.client.probe()

    def test_request_cannot_be_reflected_as_response(self):
        self.client.request=lambda q:q
        with self.assertRaises(Refused):self.client.probe()

    def test_signed_unknown_fields_and_large_body_refused(self):
        def altered(q):
            p=self.server.respond(q)['payload'];p['command']='start'
            return envelope(self.key,b'health-response-v1',p)
        self.client.request=altered
        with self.assertRaises(Refused):self.client.probe()
        self.client.request=lambda q:envelope(self.key,b'health-response-v1',{'data':'x'*9000})
        with self.assertRaises(Refused):self.client.probe()



class TLSHealth(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory()
        cls.root=Path(cls.temp.name)
        for label,san in [('trusted','IP:127.0.0.1'),('other','DNS:wrong.example.org')]:
            subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1',
                '-keyout',str(cls.root/(label+'.key')),'-out',str(cls.root/(label+'.pem')),
                '-subj','/CN=local-health-fixture','-addext','subjectAltName='+san],
                check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=15)
        cls.key=b't'*32
        cls.responder=HealthResponder('worker',cls.key,lambda:dict(worker='worker',generation=1,
            healthy=True,ready=True,configuration_sha256='a'*64,products_sha256='b'*64))
        class Handler(BaseHTTPRequestHandler):
            def log_message(self,*args):pass
            def do_POST(self):
                if self.path!='/v1/health/challenge':self.send_error(404);return
                size=int(self.headers.get('Content-Length',0))
                if not 0<size<=8192:self.send_error(413);return
                result=cls.responder.respond(json.loads(self.rfile.read(size)))
                raw=json.dumps(result).encode()
                self.send_response(200);self.send_header('Content-Length',str(len(raw)));self.end_headers()
                self.wfile.write(raw)
        cls.server=ThreadingHTTPServer(('127.0.0.1',0),Handler)
        ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(str(cls.root/'trusted.pem'),str(cls.root/'trusted.key'))
        cls.server.socket=ctx.wrap_socket(cls.server.socket,server_side=True)
        cls.thread=threading.Thread(target=cls.server.serve_forever,daemon=True);cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown();cls.server.server_close();cls.thread.join();cls.temp.cleanup()

    def test_real_loopback_tls_and_authenticated_challenge(self):
        transport=HealthHTTPS('127.0.0.1',self.server.server_port,str(self.root/'trusted.pem'))
        result=HealthCollector('worker',1,self.key,transport.probe).probe()
        self.assertTrue(result['report_verified'])

    def test_wrong_ca_does_not_fall_back_to_implicit_trust(self):
        transport=HealthHTTPS('127.0.0.1',self.server.server_port,str(self.root/'other.pem'))
        with self.assertRaises(Refused):HealthCollector('worker',1,self.key,transport.probe).probe()

    def test_hostname_is_not_accepted_as_pinned_worker_address(self):
        with self.assertRaises(ValueError):HealthHTTPS('example.org',8443,str(self.root/'trusted.pem'))


if __name__=='__main__':unittest.main()
