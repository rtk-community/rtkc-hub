"""Fail-closed two-node transition protocol. Adapters must enforce real fencing.

This module never treats a failed ping or a lost VRRP advertisement as fencing.
The supplied local tests use process isolation, not physical machine isolation.
"""
import copy
import secrets
import math
import time

# Last transitions kept in the private state (promotion, rejoin): start, end and result only.
TRANSITIONS_MAX = 20


class Refused(RuntimeError):
    pass


class Controller:
    def __init__(self, node, peer, store, adapter, monotonic, failure_seconds=30, wallclock=time.time):
        if not node or not peer or node == peer:
            raise Refused('distinct node identities required')
        self.node, self.peer = node, peer
        self.store, self.io, self.clock = store, adapter, monotonic
        if type(failure_seconds) is not int or not 30<=failure_seconds<=300:
            raise Refused('failure window must be 30..300 seconds')
        self.failure_seconds=failure_seconds
        # Wall clock for the transition record only; decisions use the monotonic clock.
        self.wallclock = wallclock
        self.poisoned = False
        self.failed_since = None
        self.last_tick = None
        try:
            self.state = copy.deepcopy(store.load())
            valid = (isinstance(self.state, dict) and type(self.state.get('schema')) is int and self.state.get('schema') == 1 and self.state.get('node') == node
                and self.state.get('peer') == peer and self.state.get('role') in
                ('standby', 'active', 'blocked', 'promoting', 'joining')
                and type(self.state.get('generation')) is int and self.state['generation'] >= 0
                and isinstance(self.state.get('events'), list) and len(self.state['events']) <= 100
                and isinstance(self.state.get('transitions', []), list)
                and len(self.state.get('transitions', [])) <= TRANSITIONS_MAX)
            if not valid:
                raise Refused('invalid persisted state')
        except Exception:
            for action in (self.io.withdraw_address, self.io.stop_services):
                try:
                    action()
                except Exception:
                    pass  # Keep the load failure; no serving authority may be granted.
            raise
        # Restarting the controller is not authority to resume serving a former primary.
        if self.state['role'] != 'standby':
            self._withdraw('restart_requires_review')

    def _record(self, role, reason):
        candidate = copy.deepcopy(self.state)
        candidate.update(role=role, reason=reason)
        candidate['generation'] += 1
        candidate['events'] = (candidate.get('events', []) + [{
            'generation': candidate['generation'], 'role': role, 'reason': reason}])[-100:]
        self.store.save(candidate)  # durable intent before any enabling operation
        self.state = candidate

    def _withdraw(self, reason):
        # Revoke local authority before any fallible stop or disk operation.
        self.poisoned = True
        # Always attempt both withdrawal operations, even if one fails.
        errors = []
        for action in (self.io.withdraw_address, self.io.stop_services):
            try:
                action()
            except Exception:
                errors.append(True)
        self.failed_since = None
        self._record('blocked', 'withdrawal_failed' if errors else reason)
        if errors:
            raise Refused('withdrawal incomplete; peer still requires independent fencing')

    def tick(self, observation):
        if self.poisoned:
            return
        now = self.clock()
        if type(now) not in (int,float) or not math.isfinite(now):
            self.failed_since=None;self.last_tick=None
            raise Refused('finite monotonic clock required')
        # A daemon suspension or clock regression must not count as continuous failure evidence.
        gap = self.last_tick is None or now < self.last_tick or now - self.last_tick > 7.5
        self.last_tick = now
        if gap:
            self.failed_since = None
        if self.state['role'] == 'active':
            if not observation.get('gateway_ok') or not observation.get('local_healthy'):
                self._withdraw('active_health_lost')
            return
        if self.state['role'] != 'standby':
            return
        if observation.get('peer_healthy') or not observation.get('gateway_ok'):
            self.failed_since = None
            return
        if self.failed_since is None:
            self.failed_since = now
        elif now - self.failed_since >= self.failure_seconds:
            self.promote(observation, origin='automatic')

    def _wall_ms(self):
        try:
            now = self.wallclock()
        except Exception:
            return None
        if type(now) not in (int, float) or not math.isfinite(now) or now < 0:
            return None
        return int(now * 1000)

    def _transition(self, kind, origin, started, result):
        """Durable record of one attempted transition: what, who asked, start, end, result.

        No adapter output, error text, address or credential is kept. A wall clock that cannot
        be read is recorded as null, never invented."""
        candidate = copy.deepcopy(self.state)
        candidate['transitions'] = (candidate.get('transitions', []) + [dict(
            kind=kind, origin=origin, started_unix_ms=started, ended_unix_ms=self._wall_ms(),
            result=result, generation=candidate['generation'])])[-TRANSITIONS_MAX:]
        self.store.save(candidate)
        self.state = candidate

    def _note(self, kind, origin, started, result):
        # The transition's own outcome is what the caller must see: a record that cannot be
        # written is lost (the next durable record will fail the same way and say so).
        try:
            self._transition(kind, origin, started, result)
        except Exception:
            pass

    def promote(self, observation, origin='operator'):
        if self.poisoned or self.state['role'] != 'standby':
            raise Refused('only an admitted standby may promote')
        if not all(observation.get(k) is True for k in (
                'gateway_ok', 'local_recovery', 'wal_replay_complete',
                'synchronous_history', 'private_files_match')):
            raise Refused('standby admission incomplete')
        started = self._wall_ms()
        self._record('promoting', 'promotion_intent')
        nonce = secrets.token_hex(32)
        try:
            proof = self.io.fence(self.peer, nonce)
            if (not isinstance(proof, dict) or proof.get('peer') != self.peer
                    or proof.get('nonce') != nonce or proof.get('isolated') is not True):
                raise Refused('fresh peer isolation evidence required')
            # An adapter must recheck physical fencing, not merely echo the earlier result.
            if self.io.verify_fence(self.peer, nonce) is not True:
                raise Refused('peer isolation no longer assured')
            self.io.promote_database()
            if self.io.database_is_primary() is not True:
                raise Refused('database promotion not confirmed')
            if self.io.verify_fence(self.peer, nonce) is not True:
                raise Refused('peer isolation lost during database promotion')
            self.io.start_services()
            if self.io.services_healthy() is not True:
                raise Refused('services not ready')
            if self.io.verify_fence(self.peer, nonce) is not True:
                raise Refused('peer isolation lost before publication')
            self._record('active', 'fenced_promotion')
            self.io.publish_address()
            self.failed_since = None
        except BaseException:
            try:
                self._withdraw('promotion_failed')
            finally:
                self._note('promote', origin, started, 'failed')
            raise
        self._note('promote', origin, started, 'ok')

    def rejoin(self, observation):
        if self.state['role'] != 'blocked' or not all(observation.get(k) is True for k in (
                'peer_healthy', 'peer_primary', 'local_stopped', 'same_database_system')):
            raise Refused('explicit rejoin prerequisites missing')
        started = self._wall_ms()
        self._record('joining', 'operator_rejoin')
        try:
            self.io.withdraw_address()
            self.io.stop_services()
            self.io.rewind_to_peer()
            self.io.start_standby()
            if self.io.database_is_standby() is not True:
                raise Refused('read-only standby not confirmed')
            self._record('standby', 'rejoin_complete')
            self.poisoned = False
            self.failed_since = None
            self.last_tick = None
        except BaseException:
            try:
                self._withdraw('rejoin_failed')
            finally:
                self._note('rejoin', 'operator', started, 'failed')
            raise
        self._note('rejoin', 'operator', started, 'ok')

    def status(self, observation):
        lag = observation.get('replication_lag_seconds')
        sync_age = observation.get('file_sync_age_seconds')
        alerts = []
        if not observation.get('peer_healthy'):
            alerts.append('peer_unreachable')
        if type(lag) not in (int, float) or not math.isfinite(lag) or lag < 0:
            lag = None
            alerts.append('replication_unknown')
        elif lag > 60:
            alerts.append('replication_late')
        if type(sync_age) not in (int, float) or not math.isfinite(sync_age) or sync_age < 0:
            sync_age = None
        if self.poisoned or self.state['role'] == 'blocked':
            alerts.append('operator_review_required')
        return {**copy.deepcopy(self.state),
                'role': 'blocked' if self.poisoned else self.state['role'],
                'persisted_role': self.state['role'], 'local_authority_revoked': self.poisoned,
                'replication_lag_seconds': lag,
                'file_sync_age_seconds': sync_age, 'alerts': alerts}
