import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from controller import Refused
from state import StateStore
from worker_runtime import WorkerRuntime
import test_output_ingress as fixtures


# This harmless child reads the actual generated job file and uploads one chunk.
# It is deliberately not a Ginan engine or a scientific validation.
CHILD=r'''
import base64,json,socket,sys,time,urllib.parse
c=json.load(open(sys.argv[1]));o=c['outputs'];s=o['streams'][o['streams']['labels'][0]]
u=urllib.parse.urlsplit(s['url']);m=o['metadata']
auth=base64.b64encode((m['user']+':'+m['pass']).encode())
with socket.create_connection((u.hostname,u.port),timeout=3) as conn:
 conn.sendall(('POST '+u.path+' HTTP/1.1\r\n').encode()+b'Authorization: Basic '+auth+b'\r\nTransfer-Encoding: chunked\r\n\r\n')
 response=b''
 while b'\r\n\r\n' not in response:response+=conn.recv(1024)
 if not response.startswith(b'HTTP/1.1 200'):sys.exit(3)
 conn.sendall(b'3\r\nSSR\r\n')
 time.sleep(30)
'''


class Runtime(unittest.TestCase):
    @classmethod
    def setUpClass(cls):fixtures.Ingress.setUpClass()
    @classmethod
    def tearDownClass(cls):fixtures.Ingress.tearDownClass()
    def setUp(self):
        self.fixture=fixtures.Ingress();self.fixture.setUp()
        self.temp=tempfile.TemporaryDirectory();self.root=Path(self.temp.name)
        os.chmod(self.root,0o700)
        with StateStore(self.root) as store:
            store.save(dict(schema=1,worker='worker',generation=0,phase='idle'))
        self.products=self.root/'products';self.products.write_bytes(b'fixture-products')
        self.product_hash=hashlib.sha256(self.products.read_bytes()).hexdigest()
        self.children=[];self.bad=False
        def launch(worker,generation,configuration,products):
            p=subprocess.Popen([sys.executable,'-c',CHILD,str(configuration)],
                stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            self.children.append(p);return p
        def isolate(worker,generation,nonce,process):
            self.assertTrue(self.runtime.source is None)
            if self.bad:raise Refused('fixture isolation refused')
            if process.poll() is None:process.terminate()
            process.wait(timeout=3)
            return dict(worker=worker,generation=generation,nonce=nonce,stopped=True)
        def client(worker,generation):
            self.assertEqual((worker,generation),('worker',1))
            return self.fixture.output_client()
        self.runtime=WorkerRuntime('worker',self.root,launch,isolate,client)
    def tearDown(self):
        self.bad=False;self.runtime.close()
        for child in self.children:
            if child.poll() is None:child.kill()
            child.wait(timeout=3)
        self.fixture.tearDown();self.temp.cleanup()
    def prepare(self):
        return self.runtime.prepare(1,self.configuration(),'SSR',self.products,self.product_hash)
    def configuration(self):
        return {'outputs':{'streams':{'SSR':{'url':'http://unused.invalid','messages':{}}}}}
    def test_actual_child_configuration_to_authenticated_gate_and_ordered_stop(self):
        report=self.prepare();file=self.root/self.runtime.filename
        self.assertEqual(file.stat().st_mode&0o777,0o600)
        self.assertEqual(self.children,[])
        with self.assertRaises((OSError,Refused)):
            WorkerRuntime('worker',self.root,None,None,None)
        self.runtime.start(1,report['configuration_sha256'],self.product_hash)
        self.assertEqual(self.fixture.exact(self.fixture.reader,3),b'SSR')
        self.assertTrue(self.runtime.snapshot()['healthy'])
        self.runtime.stop()
        self.assertFalse(file.exists())
        self.assertIsNotNone(self.children[0].poll())
        self.assertEqual(self.fixture.reader.recv(1),b'')
    def test_failed_isolation_keeps_lock_and_private_evidence(self):
        report=self.prepare();file=self.root/self.runtime.filename
        self.runtime.start(1,report['configuration_sha256'],self.product_hash)
        self.assertEqual(self.fixture.exact(self.fixture.reader,3),b'SSR')
        self.bad=True
        with self.assertRaises(Refused):self.runtime.close()
        self.assertFalse(self.runtime.closed)
        self.assertTrue(file.exists())
        with self.assertRaises((OSError,Refused)):StateStore(self.root)
        self.assertEqual(self.fixture.reader.recv(1),b'')
    def test_bad_product_identity_does_not_leave_listener_or_config(self):
        self.product_hash='0'*64
        with self.assertRaises(Refused):self.prepare()
        self.assertIsNone(self.runtime.source)
        self.assertIsNone(self.runtime.filename)
        self.assertEqual(list(self.root.glob('job-*.json')),[])
        self.assertEqual(self.children,[])

    def test_standby_shares_logical_identity_but_never_private_credentials(self):
        first=self.prepare()
        directory=self.root/'standby';directory.mkdir(mode=0o700)
        with StateStore(directory) as store:
            store.save(dict(schema=1,worker='standby',generation=0,phase='idle'))
        with WorkerRuntime('standby',directory,None,None,lambda *a:None) as standby:
            second=standby.prepare(2,self.configuration(),'SSR',self.products,self.product_hash)
            self.assertEqual(first['configuration_sha256'],second['configuration_sha256'])
            self.assertEqual(first['products_sha256'],second['products_sha256'])
            self.assertNotEqual(self.runtime.runtime_manifest.sha256,standby.runtime_manifest.sha256)
            self.assertTrue(first['ready'] and second['ready'])
        self.assertEqual(self.children,[])

    def test_changed_private_runtime_refuses_start_even_with_same_logical_hash(self):
        report=self.prepare()
        (self.root/self.runtime.filename).write_bytes(b'changed-runtime')
        self.assertFalse(self.runtime.snapshot()['ready'])
        with self.assertRaises(Refused):
            self.runtime.start(1,report['configuration_sha256'],self.product_hash)
        self.assertEqual(self.children,[])
        # No process launched; the blocked intent still needs explicit review.
        self.assertTrue(self.runtime.slot.poisoned)
        # Fixture-only reconciliation after proving no child was launched.
        self.runtime.slot.poisoned=False
        self.runtime.slot._record('idle')


if __name__=='__main__':unittest.main()
