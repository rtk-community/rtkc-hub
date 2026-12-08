import hashlib
from pathlib import Path
import tempfile
import unittest
from controller import Refused
from health_protocol import HealthResponder, HealthCollector
from prepared_job import PreparedJob


class Prepared(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.config = Path(self.temp.name)/'config'
        self.products = Path(self.temp.name)/'products'
        self.config.write_bytes(b'fixture configuration')
        self.products.write_bytes(b'fixture product inventory')
        self.csha = hashlib.sha256(self.config.read_bytes()).hexdigest()
        self.psha = hashlib.sha256(self.products.read_bytes()).hexdigest()
        self.now = 0
        self.idle = True
        self.job = PreparedJob('b', 2, self.config, self.products, self.csha, self.psha,
            lambda:self.idle, lambda:self.now)
    def tearDown(self):self.job.close();self.temp.cleanup()
    def test_signed_next_generation_ready_without_engine_launch(self):
        responder = HealthResponder('b', b'p'*32, self.job.snapshot)
        report = HealthCollector('b', 2, b'p'*32, responder.respond).probe()
        self.assertTrue(report['healthy']);self.assertTrue(report['ready'])
        with self.assertRaises(Refused):HealthCollector('b', 1, b'p'*32, responder.respond).probe()
    def test_busy_unknown_and_numeric_idle_are_not_ready(self):
        for value in (False, None, 1):
            self.idle = value
            self.assertFalse(self.job.snapshot()['ready'])
    def test_mutated_inputs_and_closed_preparation_refuse_readiness(self):
        self.config.write_bytes(b'changed')
        self.assertFalse(self.job.snapshot()['ready'])
        self.job.close()
        self.assertFalse(self.job.snapshot()['healthy'])
    def test_slow_idle_observation_and_wrong_hash_are_refused(self):
        def slow():self.now+=2;return True
        self.job.idle_check=slow
        self.assertFalse(self.job.snapshot()['ready'])
        with self.assertRaises(Refused):
            PreparedJob('b',2,self.config,self.products,'0'*64,self.psha,lambda:True)


if __name__=='__main__':unittest.main()
