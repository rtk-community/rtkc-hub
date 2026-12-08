import unittest
from compute_monitor import ComputeMonitor
from ginan_controller import GinanController
from health_protocol import HealthCollector, HealthResponder
from test_ginan_controller import Store, Adapter


class MonitorTests(unittest.TestCase):
    def setUp(self):
        self.now = 0
        self.io = Adapter()
        self.c = GinanController(['a', 'b'], Store(), self.io, monotonic=lambda: self.now)
        self.c.handover('a', 'c'*64, 'd'*64)
        self.ready = True
        self.bad_digest = False
        self.unreachable = False
        self.delay = 0
        self.gateway = True
        self.m = ComputeMonitor(self.c, self.collect, lambda: self.gateway, lambda: self.now)

    def collect(self, worker, generation):
        key = (b'a' if worker == 'a' else b'b') * 32
        def snapshot():
            return dict(worker=worker, generation=generation, healthy=worker == 'b',
                        ready=self.ready, configuration_sha256=('e' if self.bad_digest else 'c')*64,
                        products_sha256='d'*64)
        responder = HealthResponder(worker, key, snapshot)
        def request(q):
            if self.unreachable: raise OSError('remote sensitive detail')
            self.now += self.delay
            return responder.respond(q)
        return HealthCollector(worker, generation, key, request, lambda: self.now)

    def test_signed_reports_drive_one_cold_handover_without_publication(self):
        for t in range(0, 31, 5):
            self.now = t
            result = self.m.step()
        self.assertEqual(result, 'handover_started')
        self.assertEqual((self.c.state['worker'], self.c.state['generation']), ('b', 2))
        self.assertIn('stop:a', self.io.calls)
        self.assertEqual(self.io.calls.count('start:b'), 1)
        self.assertFalse(self.c.accepts('b', 2))

    def test_transport_failure_resets_window(self):
        self.m.step()
        self.now = 5; self.unreachable = True
        self.assertEqual(self.m.step(), 'observation_refused')
        self.assertIsNone(self.c.failed_since)
        self.assertNotIn('start:b', self.io.calls)

    def test_combined_freshness_even_when_each_report_is_fresh(self):
        self.delay = 3
        self.assertEqual(self.m.step(), 'observation_refused')
        self.assertIsNone(self.c.failed_since)

    def test_mismatch_unready_gateway_and_standby_hub_refused(self):
        for field in ('bad_digest', 'ready', 'gateway'):
            with self.subTest(field=field):
                setattr(self, field, field == 'bad_digest')
                self.assertEqual(self.m.step(), 'observation_refused')
                setattr(self, field, field != 'bad_digest')
        self.io.authority = False
        self.assertEqual(self.m.step(), 'not_authoritative')
        self.assertNotIn('start:b', self.io.calls)

    def test_job_change_during_collection_refused(self):
        self.m.gateway_check = lambda: self.c.state.update(reason='changed') or True
        self.assertEqual(self.m.step(), 'observation_refused')
        self.assertNotIn('start:b', self.io.calls)

    def test_fence_failure_propagates_without_start(self):
        self.io.stop = False
        with self.assertRaises(Exception):
            for t in range(0, 31, 5):
                self.now = t; self.m.step()
        self.assertEqual(self.c.state['phase'], 'blocked')
        self.assertNotIn('start:b', self.io.calls)


if __name__ == '__main__': unittest.main()
