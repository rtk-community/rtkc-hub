"""Record of each attempted transition (promotion, rejoin): start, end, result, origin.

Fake adapters only (test_controller.Adapter): no service, address, database or machine is touched.
"""
import json
from pathlib import Path
import stat
import tempfile
import unittest
from controller import Controller, Refused, TRANSITIONS_MAX
from reporting import Reporter
from test_controller import Store, Adapter

OBS = dict(gateway_ok=True, local_healthy=True, peer_healthy=False, local_recovery=True,
           wal_replay_complete=True, synchronous_history=True, private_files_match=True)
REJOIN = dict(peer_healthy=True, peer_primary=True, local_stopped=True, same_database_system=True)


class Clock:
    """Wall clock that moves by `step` seconds at each reading."""
    def __init__(self, start=1_800_000_000.0, step=2.5):
        self.now, self.step = start, step

    def __call__(self):
        value = self.now
        self.now += self.step
        return value


class Transitions(unittest.TestCase):
    def setUp(self):
        self.store, self.io, self.wall = Store(), Adapter(), Clock()
        self.c = Controller('b', 'a', self.store, self.io, lambda: 0, wallclock=self.wall)

    def test_operator_promotion_records_start_end_and_success_durably(self):
        self.c.promote(OBS)
        t = self.store.state['transitions']
        self.assertEqual(len(t), 1)
        self.assertEqual(t[0]['kind'], 'promote')
        self.assertEqual(t[0]['origin'], 'operator')
        self.assertEqual(t[0]['result'], 'ok')
        self.assertEqual(t[0]['started_unix_ms'], 1_800_000_000_000)
        self.assertEqual(t[0]['ended_unix_ms'] - t[0]['started_unix_ms'], 2500)
        self.assertEqual(t[0]['generation'], self.store.state['generation'])

    def test_failed_promotion_is_recorded_after_withdrawal(self):
        self.io.fail_at = 'promote_database'
        with self.assertRaises(OSError):
            self.c.promote(OBS)
        t = self.store.state['transitions'][-1]
        self.assertEqual((t['kind'], t['result']), ('promote', 'failed'))
        self.assertEqual(self.store.state['role'], 'blocked')
        self.assertIn('withdraw_address', self.io.calls)

    def test_refused_admission_is_not_an_attempt(self):
        with self.assertRaises(Refused):
            self.c.promote(dict(OBS, wal_replay_complete=False))
        self.assertNotIn('transitions', self.store.state)

    def test_automatic_promotion_is_marked_automatic(self):
        clock = [0]
        c = Controller('b', 'a', self.store, self.io, lambda: clock[0], wallclock=self.wall)
        for n in range(7):
            clock[0] = n * 5
            c.tick(OBS)
        self.assertEqual(self.store.state['transitions'][-1]['origin'], 'automatic')

    def test_rejoin_recorded_and_list_bounded(self):
        for _ in range(TRANSITIONS_MAX):
            self.c.promote(OBS)
            self.c.tick(dict(OBS, local_healthy=False))  # withdrawal: blocked
            self.c.rejoin(REJOIN)
        t = self.store.state['transitions']
        self.assertEqual(len(t), TRANSITIONS_MAX)
        self.assertEqual(t[-1]['kind'], 'rejoin')
        self.assertEqual(t[-1]['result'], 'ok')
        # The persisted state still loads (bounded list accepted).
        Controller('b', 'a', self.store, Adapter(), lambda: 0)

    def test_unreadable_wall_clock_is_null_never_invented(self):
        c = Controller('b', 'a', self.store, self.io, lambda: 0, wallclock=lambda: float('nan'))
        c.promote(OBS)
        t = self.store.state['transitions'][-1]
        self.assertIsNone(t['started_unix_ms'])
        self.assertIsNone(t['ended_unix_ms'])

    def test_lost_record_does_not_change_the_outcome(self):
        class Flaky(Store):
            def save(self, value):
                if 'transitions' in value:
                    raise OSError('disk failure')
                super().save(value)
        store = Flaky()
        c = Controller('b', 'a', store, Adapter(), lambda: 0, wallclock=self.wall)
        c.promote(OBS)
        self.assertEqual(store.state['role'], 'active')

    def test_oversized_persisted_list_is_refused(self):
        self.store.state['transitions'] = [{}] * (TRANSITIONS_MAX + 1)
        with self.assertRaises(Refused):
            Controller('b', 'a', self.store, Adapter(), lambda: 0)


class Projection(unittest.TestCase):
    def test_reporter_writes_sanitized_private_transitions_file(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d).chmod(0o700)
            store = Store()
            c = Controller('b', 'a', store, Adapter(), lambda: 0, wallclock=Clock())
            c.promote(OBS)
            c.state['transitions'].append(dict(kind='promote', origin='operator', started_unix_ms=1,
                                               ended_unix_ms=2, result='ok', generation=1, secret='PRIVATE'))
            c.state['transitions'].append(dict(kind='erase', origin='operator', result='ok', generation=1))
            with Reporter(d, lambda: 10) as writer:
                writer.publish(c, {})
                f = Path(d) / 'transitions.json'
                self.assertEqual(stat.S_IMODE(f.stat().st_mode), 0o600)
                raw = f.read_text()
                self.assertNotIn('PRIVATE', raw)
                value = json.loads(raw)
                self.assertEqual(value['schema'], 1)
                self.assertEqual(value['node'], 'b')
                self.assertEqual(len(value['transitions']), 2)  # malformed record left out
                self.assertEqual(value['transitions'][0]['result'], 'ok')
                # Report unchanged for the Rust hub (schema 1, same fields).
                report = json.loads((Path(d) / 'state.json').read_text())
                self.assertEqual(set(report), {'schema', 'observed_unix_ms', 'node', 'hub', 'ginan'})
                before = f.stat().st_mtime_ns
                writer.publish(c, {})
                self.assertEqual(f.stat().st_mtime_ns, before)  # rewritten only on change


if __name__ == '__main__':
    unittest.main()
