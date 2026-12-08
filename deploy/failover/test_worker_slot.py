import copy
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest
from controller import Refused
from worker_slot import WorkerSlot


class Journal:
    def __init__(self):self.value=dict(schema=1,worker='a',generation=0,phase='idle');self.fail=False
    def load(self):return copy.deepcopy(self.value)
    def save(self,value):
        if self.fail:raise OSError('fixture disk failure')
        self.value=copy.deepcopy(value)


class Slot(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();root=Path(self.temp.name)
        self.config=root/'config';self.config.write_bytes(b'fixture config')
        self.products=root/'products';self.products.write_bytes(b'fixture products')
        self.sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
        self.journal=Journal();self.children=[];self.bad_proof=False
        def launch(*args):
            child=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'],
                stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            self.children.append(child);return child
        def isolate(worker,generation,nonce,process):
            # Fixture process is known not to fork. No hardware/cgroup assertion.
            if self.bad_proof:return dict(worker=worker,generation=generation,nonce='stale',stopped=True)
            if process.poll() is None:process.terminate()
            process.wait(timeout=3)
            return dict(worker=worker,generation=generation,nonce=nonce,stopped=True)
        self.launch,self.isolate=launch,isolate
        self.slot=WorkerSlot('a',self.journal,launch,isolate)
    def tearDown(self):
        self.bad_proof=False;self.journal.fail=False
        self.slot.close()
        for child in self.children:
            if child.poll() is None:child.kill()
            child.wait(timeout=3)
        self.temp.cleanup()
    def prepare(self,generation=1):self.slot.prepare(generation,self.config,self.products,self.sha(self.config),self.sha(self.products))
    def start(self):self.slot.start(1,self.sha(self.config),self.sha(self.products))
    def test_prepared_has_no_process_then_one_owned_child_and_verified_stop(self):
        self.prepare();self.assertEqual(self.children,[]);self.assertTrue(self.slot.snapshot()['ready'])
        self.start();self.assertTrue(self.slot.snapshot()['healthy'])
        with self.assertRaises(Refused):self.start()
        self.assertEqual(len(self.children),1)
        self.slot.stop();self.assertEqual(self.journal.value['phase'],'idle')
        with self.assertRaises(Refused):self.prepare(1)
        self.prepare(2)
    def test_changed_inputs_and_failed_intent_never_launch(self):
        self.prepare();self.config.write_bytes(b'changed')
        with self.assertRaises(Refused):self.start()
        self.assertEqual(self.children,[])
        self.slot.stop();self.prepare(2);self.journal.fail=True
        with self.assertRaises(OSError):self.slot.start(2,self.sha(self.config),self.sha(self.products))
        self.assertEqual(self.children,[])
    def test_restart_never_reattaches_or_relaunches_active_job(self):
        self.prepare();self.start()
        with self.assertRaises(Refused):WorkerSlot('a',self.journal,self.launch,self.isolate)
        self.assertEqual(len(self.children),1)
    def test_stale_isolation_proof_does_not_free_slot(self):
        self.prepare();self.start();self.bad_proof=True
        with self.assertRaises(Refused):self.slot.stop()
        self.assertTrue(self.slot.poisoned)
        with self.assertRaises(Refused):self.prepare(2)

    def test_parallel_start_creates_exactly_one_child(self):
        self.prepare();barrier=threading.Barrier(3);results=[]
        def contender():
            barrier.wait()
            try:self.start();results.append('started')
            except Refused:results.append('refused')
        threads=[threading.Thread(target=contender) for _ in range(2)]
        for thread in threads:thread.start()
        barrier.wait()
        for thread in threads:thread.join(timeout=3);self.assertFalse(thread.is_alive())
        self.assertCountEqual(results,['started','refused'])
        self.assertEqual(len(self.children),1)

    def test_failed_active_commit_retains_owned_process_for_isolation(self):
        original=self.journal.save
        def save(value):
            if value['phase']=='active':raise OSError('fixture commit failure')
            original(value)
        self.journal.save=save
        self.prepare()
        with self.assertRaises(OSError):self.start()
        self.assertEqual(self.journal.value['phase'],'blocked')
        self.assertEqual(len(self.children),1)
        with self.assertRaises(Refused):self.slot.snapshot()
        self.slot.stop()
        self.assertIsNotNone(self.children[0].poll())
        self.assertEqual(self.journal.value['phase'],'idle')


if __name__=='__main__':unittest.main()
