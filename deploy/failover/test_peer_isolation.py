import socket
import subprocess
import sys
import unittest

from controller import Controller, Refused
from peer_isolation import PeerIsolation
from test_controller import Adapter, Store


class IsolationTests(unittest.TestCase):
    def test_link_cut_cannot_promote_until_independent_child_is_stopped(self):
        with subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"]) as primary:
            try:
                left, right = socket.socketpair()
                with left, right:
                    right.close()
                    self.assertEqual(left.recv(1), b"")
                target = str(primary.pid)
                allowed = False

                def isolate(identity):
                    self.assertEqual(identity, target)
                    if not allowed:
                        return False
                    primary.terminate()
                    primary.wait(timeout=3)
                    return True

                def observe(identity):
                    return {"target": identity, "state": (
                        "isolated" if primary.poll() is not None else "running"
                    )}

                isolation = PeerIsolation("a", target, isolate, observe)
                observation = dict(peer_healthy=False, gateway_ok=True, local_recovery=True,
                                   wal_replay_complete=True, synchronous_history=True,
                                   private_files_match=True)

                def attempt():
                    adapter = Adapter()
                    adapter.fence = isolation.fence
                    adapter.verify_fence = isolation.verify_fence
                    store = Store()
                    return adapter, store, Controller("b", "a", store, adapter, lambda: 0)

                adapter, store, standby = attempt()
                with self.assertRaises(Refused):
                    standby.promote(observation)
                self.assertEqual(store.load()["role"], "blocked")
                self.assertNotIn("promote_database", adapter.calls)
                self.assertIsNone(primary.poll())

                allowed = True
                adapter, store, standby = attempt()
                standby.promote(observation)
                self.assertIsNotNone(primary.poll())
                self.assertEqual(store.load()["role"], "active")
                self.assertIn("publish_address", adapter.calls)
                self.assertFalse(isolation.verify_fence("a", "0" * 64))
            finally:
                if primary.poll() is None:
                    primary.kill()
