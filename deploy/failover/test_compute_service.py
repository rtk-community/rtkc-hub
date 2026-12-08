import threading
import unittest
from controller import Refused
from compute_service import ComputeService
import test_publishing as fixtures


class Lifecycle(unittest.TestCase):
    # Reuse fixture setup without duplicating its already qualified tests.
    def setUp(self):
        fixtures.Publication.setUp(self)
        owner = self
        class Monitor:
            controller = owner.controller
            def step(self): return 'no_verified_failure'
        self.service = ComputeService(self.controller, Monitor(), self.adapter,
            lambda state: dict(self.evidence), lambda: self.now)

    def tearDown(self):fixtures.Publication.tearDown(self)

    def test_loop_admits_and_renews_only_fresh_independent_evidence(self):
        self.assertEqual(self.service.step(), 'publishing')
        self.now=2
        self.assertEqual(self.service.step(), 'publishing')
        self.assertEqual(self.gate.current, ('a', 1, 7))
        self.service.evidence=lambda state:None
        self.assertEqual(self.service.step(), 'qualification_pending')
        self.assertEqual(self.controller.state['phase'], 'converging')
        self.assertIsNone(self.gate.current)

    def test_slow_collection_blocks_before_publication(self):
        def slow(state):
            self.now+=3
            return dict(self.evidence)
        self.service.evidence=slow
        with self.assertRaises(Refused):self.service.step()
        self.assertEqual(self.controller.state['phase'], 'blocked')
        self.assertIsNone(self.gate.current)

    def test_changed_job_during_collection_cannot_publish_old_evidence(self):
        def changed(state):
            self.controller.state['generation']+=1
            return dict(self.evidence)
        self.service.evidence=changed
        with self.assertRaises(Refused):self.service.step()
        self.assertEqual(self.controller.state['phase'], 'blocked')
        self.assertIsNone(self.gate.current)

    def test_standby_does_not_collect_evidence_or_start_worker(self):
        self.deployment.authority=False
        self.service.evidence=lambda state:self.fail('standby cannot collect/admit')
        self.assertEqual(self.service.step(), 'not_authoritative')
        self.assertIsNone(self.gate.current)

    def test_run_shutdown_closes_publishing_authority(self):
        self.service.step()
        stop=threading.Event()
        stop.set()
        self.service.run(stop)
        self.assertEqual(self.controller.state['phase'], 'blocked')
        self.assertTrue(self.controller.poisoned)
        self.assertIsNone(self.gate.current)


if __name__=='__main__':unittest.main()
