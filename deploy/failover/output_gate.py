"""Owned output sessions, fenced by generation and short monotonic authority lease.

The ingress authenticates a worker before opening a session. This module is not
that remote authentication protocol and does not certify GNSS payloads. Sinks
must be dedicated connected sockets owned exclusively by the gate.
"""
import math
import secrets
import socket
import threading
import time
from controller import Refused
from ntrip_sink import NtripSink


class OutputGate:
    def __init__(self, clock=time.monotonic, sessions=8):
        if type(sessions) is not int or not 1 <= sessions <= 8:
            raise Refused('output session budget must be one to eight')
        self.clock, self.limit = clock, sessions
        self.lock = threading.RLock()
        self.current = None
        self.sessions = {}
        self.last_time = None

    def _now(self):
        now = self.clock()
        if (type(now) not in (int, float) or not math.isfinite(now)
                or (self.last_time is not None and now < self.last_time)):
            self._deny()
            raise Refused('output clock unavailable')
        self.last_time = now
        return now

    def _deny(self):
        self.current = None
        for stream in self.sessions.values():
            try: stream.shutdown(socket.SHUT_RDWR)
            except OSError: pass
            stream.close()
        self.sessions.clear()

    def deny(self):
        with self.lock:
            self._deny()

    def grant(self, worker, generation, authority, lease_seconds=5):
        """Only the authoritative controller calls after independent admission.

        authority is its exact boolean decision, never a worker-supplied flag.
        Renewal closes existing sessions too; clients must authenticate again.
        """
        with self.lock:
            self._deny()
            now = self._now()
            if (authority is not True or not isinstance(worker, str) or not worker
                    or len(worker) > 64 or not all(c.isascii() and (c.isalnum() or c in '_-') for c in worker)
                    or type(generation) is not int or generation < 1
                    or type(lease_seconds) not in (int, float)
                    or not math.isfinite(lease_seconds) or not 0 < lease_seconds <= 5):
                raise Refused('qualified current authority required')
            self.current = (worker, generation, now + lease_seconds)

    def renew(self, worker, generation, authority, lease_seconds=5):
        """Preserve sessions only for the exact still-authorized live generation.

        Expired/revoked admission cannot be resurrected by a renewal. A fresh
        grant after reconciliation remains necessary and closes old sessions.
        """
        with self.lock:
            try:
                now = self._admitted(worker, generation)
                if (authority is not True or type(lease_seconds) not in (int, float)
                        or not math.isfinite(lease_seconds) or not 0 < lease_seconds <= 5):
                    raise Refused('fresh qualified renewal required')
                self.current = (worker, generation, now + lease_seconds)
            except BaseException:
                self._deny()
                raise

    def _admitted(self, worker, generation):
        now = self._now()
        if self.current is None or now >= self.current[2]:
            self._deny()
            raise Refused('output authority absent or expired')
        if type(generation) is not int or (worker, generation) != self.current[:2]:
            raise Refused('output identity refused')
        return now

    def open(self, worker, generation, stream):
        with self.lock:
            self._admitted(worker, generation)
            if len(self.sessions) >= self.limit:
                raise Refused('output session budget exceeded')
            if not isinstance(stream, NtripSink) and (not isinstance(stream, socket.socket) or stream.type != socket.SOCK_STREAM):
                raise Refused('dedicated stream socket required')
            stream.getpeername()  # Must already be connected; never dials a caster.
            if any(existing.fileno() == stream.fileno() for existing in self.sessions.values()):
                raise Refused('socket already owned')
            token = secrets.token_hex(32)
            self.sessions[token] = stream
            return token

    def check(self, worker, generation):
        with self.lock:
            self._admitted(worker, generation)

    def forward(self, token, worker, generation, payload):
        with self.lock:
            now = self._admitted(worker, generation)
            stream = self.sessions.get(token)
            if stream is None or not isinstance(payload, bytes) or not 0 < len(payload) <= 4096:
                raise Refused('output session or payload refused')
            # Serialize write and revoke. A failed/partial write closes all admission:
            # retrying this payload could duplicate bytes already delivered.
            try:
                stream.settimeout(min(1, self.current[2] - now))
                stream.sendall(payload)
                self._admitted(worker, generation)
            except BaseException:
                self._deny()
                raise Refused('output delivery uncertain; no automatic retry') from None

    def expire(self):
        """Owner timer closes idle sessions too; forwards always check their lease."""
        with self.lock:
            now = self._now()
            if self.current is not None and now >= self.current[2]: self._deny()

    def release(self, token):
        with self.lock:
            stream = self.sessions.pop(token, None)
            if stream is not None:
                try: stream.shutdown(socket.SHUT_RDWR)
                except OSError: pass
                stream.close()

    def close(self): self.deny()
    def __enter__(self): return self
    def __exit__(self, *args): self.close()
