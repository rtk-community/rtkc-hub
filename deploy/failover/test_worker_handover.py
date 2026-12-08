"""Two actual local children, durable journals and TLS output. NOT real Ginan.

Failure-window clock is accelerated; product qualification is an explicit fixture
predicate. This proves orchestration, never WAN timing or GNSS quality.
"""
import hashlib
from contextlib import nullcontext
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import unittest
from compute_monitor import ComputeMonitor
from controller import Refused
from ginan_controller import GinanController
from ginan_install import WorkerDeployment
from ginan_site import SiteAuthority, prepare_pair
from health_protocol import HealthCollector, HealthResponder
from output_client import OutputClient
from state import StateStore
from worker_runtime import WorkerRuntime
import test_output_ingress as fixtures
from test_worker_runtime import CHILD


class Handover(unittest.TestCase):
    @classmethod
    def setUpClass(cls):fixtures.Ingress.setUpClass()
    @classmethod
    def tearDownClass(cls):fixtures.Ingress.tearDownClass()

    def test_actual_worker_failure_cold_replacement_and_generation_gated_bytes(self):
        f=fixtures.Ingress();f.setUp()
        workers={};children={};readers=[];store=None
        keys={'a':b'a'*32,'b':b'b'*32}
        f.server.keys=keys.copy();f.gate.deny()
        temporary=tempfile.TemporaryDirectory()
        try:
            with nullcontext(temporary.name) as directory:
                root=Path(directory);products=root/'products';products.write_bytes(b'fixture-products')
                psha=hashlib.sha256(products.read_bytes()).hexdigest()
                base={'outputs':{'streams':{'SSR':{'url':'http://unused.invalid','messages':{}}}}}
                def client(worker,generation):
                    return OutputClient('127.0.0.1',f.server.server_address[1],
                        str(fixtures.fixtures.TLSHealth.root/'trusted.pem'),worker,generation,keys[worker])
                def launch(worker,generation,configuration,manifest):
                    # Output starts only after fixture admission, not liveness.
                    wait='from pathlib import Path\nimport time,sys\nwhile not Path(sys.argv[2]).exists():time.sleep(.01)\n'
                    p=subprocess.Popen([sys.executable,'-c',wait+CHILD,str(configuration),str(root/(worker+'.admit'))],
                        stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
                    children[worker]=p;return p
                def isolate(worker,generation,nonce,process):
                    if process.poll() is None:process.terminate()
                    process.wait(timeout=3)
                    return dict(worker=worker,generation=generation,nonce=nonce,stopped=True)
                for worker,generation in (('a',1),('b',2)):
                    path=root/worker;path.mkdir(mode=0o700)
                    with StateStore(path) as state:
                        state.save(dict(schema=1,worker=worker,generation=0,phase='idle'))
                    workers[worker]=WorkerRuntime(worker,path,launch,isolate,client)
                csha, _ = prepare_pair(workers['a'], workers['b'], 1, base, 'SSR', products, psha)
                site = dict(role='active', authority_revoked=False, generation=8)
                authority = SiteAuthority(lambda: site, lambda: True, 8)
                owner=self
                class Adapter(WorkerDeployment):
                    qualified=False
                    def __init__(self):
                        super().__init__(workers, authority, f.gate.deny, lambda _: self.qualified)
                    def start_cold(self,worker,generation,csha,psha):
                        self.qualified=False
                        if worker=='b':owner.assertIsNotNone(children['a'].poll())
                        super().start_cold(worker,generation,csha,psha)
                    def allow_outputs(self,worker,generation):
                        f.gate.grant(worker,generation,True)
                        (root/(worker+'.admit')).touch()
                path=root/'controller';path.mkdir(mode=0o700);store=StateStore(path)
                store.save(dict(schema=1,kind='ginan',generation=0,worker=None,phase='idle'))
                adapter=Adapter();now=[0]
                controller=GinanController(('a','b'),store,adapter,lambda:now[0])
                controller.handover('a',csha,psha)
                def evidence():return {k:controller.state[k] for k in
                    ('worker','generation','configuration_sha256','products_sha256')}
                with self.assertRaises(Refused):controller.admit(evidence())
                adapter.qualified=True;controller.admit(evidence())
                self.assertEqual(f.exact(f.reader,3),b'SSR')
                children['a'].kill();children['a'].wait(timeout=3)
                def collect(worker,generation):
                    responder=HealthResponder(worker,keys[worker],workers[worker].snapshot)
                    return HealthCollector(worker,generation,keys[worker],responder.respond,lambda:now[0])
                monitor=ComputeMonitor(controller,collect,lambda:True,lambda:now[0])
                for tick in range(0,31,5):now[0]=tick;result=monitor.step()
                self.assertEqual(result,'handover_started')
                self.assertEqual(controller.state['phase'],'converging')
                self.assertEqual(controller.state['worker'],'b')
                self.assertEqual(store.load()['generation'],2)
                self.assertFalse(controller.accepts('a',1))
                self.assertFalse(controller.accepts('b',2))
                self.assertEqual(f.reader.recv(1),b'')
                with self.assertRaises(Refused):controller.admit(evidence())
                sink,reader=socket.socketpair();reader.settimeout(3);readers.append(reader)
                f.sinks.put_nowait(sink)
                stale=client('a',1)
                try:
                    with self.assertRaises((Refused,OSError)):stale.connect()
                finally:stale.close()
                self.assertEqual(f.sinks.qsize(),1)
                adapter.qualified=True;controller.admit(evidence())
                self.assertEqual(f.exact(reader,3),b'SSR')
                self.assertTrue(controller.accepts('b',2))
                workers['b'].stop()
                self.assertEqual(reader.recv(1),b'')
                for worker in workers.values():worker.close()
                workers.clear();store.close();store=None
        finally:
            for worker in workers.values():
                try:worker.close()
                except Exception:
                    if worker.source is not None:worker.source.close()
                    worker.store.close()
            if store is not None:store.close()
            for child in children.values():
                if child.poll() is None:child.kill()
                child.wait(timeout=3)
            for reader in readers:reader.close()
            f.tearDown()
            temporary.cleanup()


if __name__=='__main__':unittest.main()
