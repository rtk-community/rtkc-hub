import copy
import unittest
from controller import Controller, Refused


class Store:
    def __init__(self, role='standby'):
        self.state = dict(schema=1, node='b', peer='a', role=role, generation=1, events=[])
        self.fail = False

    def load(self):
        return copy.deepcopy(self.state)

    def save(self, value):
        if self.fail:
            raise OSError('disk failure')
        self.state = copy.deepcopy(value)


class Adapter:
    def __init__(self):
        self.calls = []
        self.fail_at = None
        self.proof = None

    def fence(self, peer, nonce):
        self.calls.append('fence')
        return self.proof or dict(peer=peer, nonce=nonce, isolated=True)

    def __getattr__(self, name):
        def call(*args):
            self.calls.append(name)
            if name == self.fail_at:
                raise OSError('injected failure')
            return True
        return call


class Protocol(unittest.TestCase):
    def test_noninteger_schema_withdraws_before_refusal(self):
        for schema in (True,1.0,'1'):
            store=Store();store.state['schema']=schema;adapter=Adapter()
            with self.subTest(schema=schema),self.assertRaises(Refused):
                Controller('b','a',store,adapter,lambda:0)
            self.assertEqual(adapter.calls,['withdraw_address','stop_services'])

    def setUp(self):
        self.clock = 0
        self.store, self.io = Store(), Adapter()
        self.c = Controller('b', 'a', self.store, self.io, lambda: self.clock)
        self.obs = dict(gateway_ok=True, local_healthy=True, peer_healthy=False,
                        local_recovery=True, wal_replay_complete=True,
                        synchronous_history=True, private_files_match=True)

    def test_failed_withdrawal_persistence_revokes_local_authority(self):
        self.c.promote(self.obs)
        self.store.fail = True
        with self.assertRaises(OSError):
            self.c.tick(dict(self.obs, local_healthy=False))
        self.assertEqual(self.c.state['role'], 'active')  # Last durable record only.
        status = self.c.status(self.obs)
        self.assertEqual(status['role'], 'blocked')
        self.assertEqual(status['persisted_role'], 'active')
        self.assertTrue(status['local_authority_revoked'])
        before = list(self.io.calls)
        self.c.tick(self.obs)
        self.assertEqual(self.io.calls, before)
        with self.assertRaises(Refused):self.c.promote(self.obs)

    def test_explicit_verified_rejoin_restores_standby_only(self):
        self.c.promote(self.obs)
        self.c.tick(dict(self.obs, local_healthy=False))
        self.assertTrue(self.c.poisoned)
        self.c.rejoin(dict(peer_healthy=True, peer_primary=True, local_stopped=True,
                           same_database_system=True))
        self.assertFalse(self.c.poisoned)
        self.assertEqual(self.c.status(self.obs)['role'], 'standby')
    def test_30_second_failure_then_fence_before_promotion_and_address(self):
        for n in range(6):
            self.clock = n * 5
            self.c.tick(self.obs)
        self.assertEqual(self.io.calls, [])
        self.clock = 30
        self.c.tick(self.obs)
        self.assertEqual(self.io.calls, ['fence', 'verify_fence', 'promote_database',
                         'database_is_primary', 'verify_fence', 'start_services', 'services_healthy',
                         'verify_fence', 'publish_address'])
        self.assertEqual(self.store.state['role'], 'active')

    def test_isolation_loss_withdraws_before_start_or_publication(self):
        for loss in (2, 3):
            with self.subTest(check=loss):
                store, adapter = Store(), Adapter()
                checks = []

                def verify(peer, nonce):
                    checks.append((peer, nonce))
                    return len(checks) < loss

                adapter.verify_fence = verify
                controller = Controller('b', 'a', store, adapter, lambda: 0)
                with self.assertRaises(Refused):
                    controller.promote(self.obs)
                self.assertEqual(store.load()['role'], 'blocked')
                self.assertEqual(len(set(checks)), 1)
                self.assertNotIn('publish_address', adapter.calls)
                self.assertEqual('start_services' in adapter.calls, loss == 3)
                self.assertIn('stop_services', adapter.calls)

    def test_gateway_and_missing_heartbeats_do_not_authorize_promotion(self):
        for clock in [0, 5, 10, 100, 105, 110]:
            self.clock = clock
            self.c.tick(self.obs)
        self.assertEqual(self.io.calls, [])
        self.clock = 115
        self.c.tick(dict(self.obs, gateway_ok=False))
        self.clock = 120
        self.c.tick(self.obs)
        self.assertEqual(self.io.calls, [])

    def test_recovered_peer_resets_failure_window(self):
        for n in range(6):
            self.clock = n * 5
            self.c.tick(self.obs)
        self.clock = 30
        self.c.tick(dict(self.obs, peer_healthy=True))
        self.clock = 35
        self.c.tick(self.obs)
        self.assertEqual(self.io.calls, [])

    def test_each_admission_is_mandatory(self):
        for key in ['gateway_ok','local_recovery','wal_replay_complete','synchronous_history','private_files_match']:
            with self.subTest(key=key), self.assertRaises(Refused):
                self.c.promote(dict(self.obs, **{key: False}))
        self.assertEqual(self.io.calls, [])

    def test_stale_or_wrong_fencing_evidence_is_refused(self):
        for proof in [dict(peer='a',nonce='old',isolated=True),dict(peer='other',nonce='old',isolated=True)]:
            self.setUp()
            self.io.proof = proof
            with self.assertRaises(Refused):
                self.c.promote(self.obs)
            self.assertNotIn('promote_database',self.io.calls)
            self.assertEqual(self.store.state['role'],'blocked')

    def test_failures_never_leave_serving_authority(self):
        for action in ['verify_fence','promote_database','database_is_primary','start_services','services_healthy','publish_address']:
            self.setUp()
            self.io.fail_at = action
            with self.subTest(action=action),self.assertRaises(OSError):
                self.c.promote(self.obs)
            self.assertEqual(self.io.calls[-2:],['withdraw_address','stop_services'])
            self.assertEqual(self.store.state['role'],'blocked')

    def test_disk_failure_before_intent_performs_no_promotion(self):
        self.store.fail=True
        with self.assertRaises(OSError):self.c.promote(self.obs)
        self.assertEqual(self.io.calls,[])

    def test_old_primary_restart_cannot_resume(self):
        self.c.promote(self.obs)
        self.io.calls=[]
        restarted=Controller('b','a',self.store,self.io,lambda:self.clock)
        self.assertEqual(restarted.state['role'],'blocked')
        self.assertEqual(self.io.calls,['withdraw_address','stop_services'])
        with self.assertRaises(Refused):restarted.promote(self.obs)

    def test_active_gateway_loss_withdraws_and_does_not_failback(self):
        self.c.promote(self.obs)
        self.c.tick(dict(self.obs,gateway_ok=False))
        self.assertEqual(self.store.state['role'],'blocked')
        self.clock=60
        self.c.tick(self.obs)
        self.assertEqual(self.io.calls.count('promote_database'),1)

    def test_rejoin_requires_explicit_admission_and_returns_readonly(self):
        with self.assertRaises(Refused):self.c.rejoin(self.obs)
        self.c._withdraw('test')
        self.c.rejoin(dict(peer_healthy=True,peer_primary=True,local_stopped=True,same_database_system=True))
        self.assertEqual(self.store.state['role'],'standby')
        self.assertEqual(self.io.calls[-4:],['stop_services','rewind_to_peer','start_standby','database_is_standby'])
        self.assertNotIn('publish_address',self.io.calls)

    def test_status_has_bounded_history_and_unknown_lag_alert(self):
        for _ in range(110):self.c._record('blocked','test')
        status=self.c.status({})
        self.assertEqual(len(status['events']),100)
        self.assertIn('replication_unknown',status['alerts'])
        self.assertIn('replication_late',self.c.status({'replication_lag_seconds':61})['alerts'])

    def test_corrupt_state_withdraws_instead_of_resuming(self):
        self.store.state['generation']=-1
        with self.assertRaises(Refused):Controller('b','a',self.store,self.io,lambda:0)
        self.assertEqual(self.io.calls,['withdraw_address','stop_services'])

    def test_configured_failure_window_and_nonfinite_clock(self):
        self.c=Controller('b','a',self.store,self.io,lambda:self.clock,failure_seconds=45)
        for t in range(0,45,5):self.clock=t;self.c.tick(self.obs)
        self.assertEqual(self.io.calls,[])
        self.clock=45;self.c.tick(self.obs)
        self.assertEqual(self.c.state['role'],'active')
        self.clock=float('inf')
        with self.assertRaises(Refused):self.c.tick(self.obs)


if __name__=='__main__':unittest.main()
