import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from controller import Refused
from health_protocol import HealthCollector,HealthResponder
from owned_job import OwnedJob,Manifest
from ginan_controller import GinanController
from test_ginan_controller import Store


class ProcessObservation(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.root=Path(self.temp.name)
        self.config=self.root/'config.manifest';self.config.write_text('synthetic configuration')
        self.products=self.root/'products.manifest';self.products.write_text('synthetic products')
        self.child=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'],
            stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        self.job=OwnedJob('worker',1,self.child,self.config,self.products)

    def tearDown(self):
        self.job.close()
        if self.child.poll() is None:self.child.terminate()
        self.child.wait(timeout=5)
        self.temp.cleanup()

    def test_live_owned_process_and_signed_snapshot(self):
        key=b'w'*32
        server=HealthResponder('worker',key,self.job.snapshot)
        result=HealthCollector('worker',1,key,server.respond).probe()
        self.assertTrue(result['healthy']);self.assertTrue(result['ready'])
        self.assertEqual(result['configuration_sha256'],hashlib.sha256(self.config.read_bytes()).hexdigest())

    def test_actual_process_exit_is_unhealthy_not_ready(self):
        self.child.terminate();self.child.wait(timeout=5)
        result=self.job.snapshot()
        self.assertFalse(result['healthy']);self.assertFalse(result['ready'])
        with self.assertRaises(Refused):OwnedJob('worker',2,self.child,self.config,self.products)

    def test_modified_or_replaced_manifest_closes_readiness(self):
        self.config.write_text('different configuration')
        self.assertFalse(self.job.snapshot()['ready'])
        self.config.unlink();self.config.symlink_to(self.products)
        self.assertFalse(self.job.snapshot()['ready'])

    def test_manifest_link_and_oversize_are_refused(self):
        link=self.root/'link';link.symlink_to(self.products)
        with self.assertRaises(OSError):Manifest(link)
        large=self.root/'large';large.write_bytes(b'x'*1048577)
        with self.assertRaises(Refused):Manifest(large)

    def test_closed_identity_never_reacquires_process(self):
        self.job.close()
        self.assertFalse(self.job.snapshot()['healthy'])
        self.assertFalse(self.job.snapshot()['ready'])

    def test_nonprocess_or_invalid_generation_refused(self):
        for process,generation in [(self.child.pid,1),(self.child,True),(self.child,0)]:
            with self.assertRaises(Refused):OwnedJob('worker',generation,process,self.config,self.products)

    def test_signed_process_failure_triggers_cold_replacement_not_publication(self):
        # Two real harmless child processes, signed health, controlled monitoring clock.
        # No Ginan engine or physical time-to-recovery assertion.
        test=self
        class Adapter:
            def __init__(self):self.child=None;self.job=None;self.opened=False;self.stopped=False
            def hub_is_authoritative(self):return True
            def deny_outputs(self):self.opened=False
            def start_cold(self,worker,generation,configuration,products):
                self.child=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'],
                    stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
                self.job=OwnedJob(worker,generation,self.child,test.config,test.products)
                state=self.job.snapshot()
                assert state['configuration_sha256']==configuration and state['products_sha256']==products
            def fence_worker(self,worker,nonce):
                # Fixture only: owns exactly this single non-forking process.
                if self.child.poll() is None:self.child.terminate()
                self.child.wait(timeout=5)
                self.stopped=not self.job.snapshot()['healthy']
                self.job.close()
                return dict(worker=worker,nonce=nonce,stopped=self.stopped)
            def verify_products(self,evidence):return False
            def allow_outputs(self,*args):self.opened=True
        adapter=Adapter();clock=[0]
        controller=GinanController(['primary','standby'],Store(),adapter,lambda:clock[0])
        config=hashlib.sha256(self.config.read_bytes()).hexdigest()
        products=hashlib.sha256(self.products.read_bytes()).hexdigest()
        try:
            controller.handover('primary',config,products)
            first=adapter.child
            first.terminate();first.wait(timeout=5)
            responder=HealthResponder('primary',b'r'*32,adapter.job.snapshot)
            collector=HealthCollector('primary',1,b'r'*32,responder.respond)
            for second in range(0,31,5):
                clock[0]=second
                report=collector.probe()
                controller.tick(dict(report,worker_healthy=report['healthy'],gateway_ok=True,
                    standby='standby',standby_ready=True))
            self.assertTrue(adapter.stopped)
            self.assertIsNot(adapter.child,first)
            self.assertTrue(adapter.job.snapshot()['healthy'])
            self.assertEqual(controller.state['worker'],'standby')
            self.assertEqual(controller.state['generation'],2)
            self.assertEqual(controller.state['phase'],'converging')
            self.assertFalse(controller.accepts('primary',1))
            self.assertFalse(controller.accepts('standby',2))
            self.assertFalse(adapter.opened)
        finally:
            if adapter.job:adapter.job.close()
            if adapter.child:
                if adapter.child.poll() is None:adapter.child.terminate()
                adapter.child.wait(timeout=5)


if __name__=='__main__':unittest.main()
