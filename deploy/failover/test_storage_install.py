import json
import os
import subprocess
from pathlib import Path
import socket
import tempfile
from threading import Event, Thread
import unittest

from storage_install import controller, provision
from storage_lease import MaintenanceGate, ProducerLease


class Adapter:
    def registry(self):
        return {"datasets": [], "targets": []}


class InstallTests(unittest.TestCase):
    def test_private_socket_and_journal_survive_controller_restart(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "controller"
            provision(root, ["archives"])
            with self.assertRaises(FileExistsError):
                provision(root)
            with ProducerLease(str(root / "leases"), "archives"):
                with MaintenanceGate(str(root / "leases")) as gate:
                    with self.assertRaises(BlockingIOError):
                        gate.stopped_dataset("archives")
            with MaintenanceGate(str(root / "leases")) as gate:
                gate.stopped_dataset("archives")
            for _ in range(2):
                with controller(root, Adapter()) as service:
                    stop = Event()
                    worker = Thread(target=service.run, args=(stop,))
                    worker.start()
                    try:
                        with socket.socket(socket.AF_UNIX) as client:
                            client.settimeout(3)
                            client.connect(str(root / "socket/control.sock"))
                            client.sendall(b'{"command":"storage_status"}\n')
                            reply = json.loads(client.makefile("rb").readline())
                        self.assertTrue(reply["ok"] and reply["status"]["available"])
                    finally:
                        stop.set()
                        worker.join(3)

    def test_external_writer_holds_lease_after_exec(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "controller"
            provision(root, ["archives"])
            script = Path(__file__).with_name("storage-writer.sh")
            env = dict(os.environ, RTKC_STORAGE_LOCK_DIR=str(root / "leases"),
                       RTKC_STORAGE_DATASETS="archives")
            with subprocess.Popen(
                ["bash", str(script), "bash", "-c", "echo ready; read -r line"],
                env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            ) as child:
                try:
                    self.assertEqual(child.stdout.readline(), b"ready\n")
                    with MaintenanceGate(str(root / "leases")) as gate:
                        with self.assertRaises(BlockingIOError):
                            gate.stopped_dataset("archives")
                finally:
                    child.communicate(b"exit\n", timeout=5)
            with MaintenanceGate(str(root / "leases")) as gate:
                gate.stopped_dataset("archives")
