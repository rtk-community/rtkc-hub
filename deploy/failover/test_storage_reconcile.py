from contextlib import nullcontext
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock

from state import StateStore
from storage_reconcile import IDLE, inspect, reconcile


class ReconcileTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for directory in ("job", "copy"):
            (self.root / directory).mkdir(mode=0o700)
        self.candidate = "storage-copy-" + "a" * 32
        self.copy_path = str(self.root / "ssd" / self.candidate)
        self.job = {"schema": 1, "phase": "uncertain", "last_phase": "resuming",
                    "dataset": "db", "target": "ssd", "candidate": self.candidate}
        self.copy = {"schema": 1, "phase": "verified_copy", "candidate": self.candidate}
        self.save("job", self.job)
        self.save("copy", self.copy)
        self.service, self.adapter = Mock(), Mock()
        self.service.configuration.load.return_value = {"data_directory": self.copy_path}
        self.service.active_directory.return_value = self.copy_path
        self.service.identifier = "123"
        self.service.control_for.return_value.identity.return_value = {"system_identifier": "123"}
        self.service.control_for.return_value.running.return_value = True
        self.adapter.exclusive.return_value = nullcontext()
        self.adapter.resolve.return_value = {"source": "/original", "destination": str(self.root / "ssd")}
        self.adapter.healthy.return_value = True
        self.options = {"adapter": self.adapter, "postgres_services": {"db": self.service}}
        self.fingerprint = inspect(self.root)["sha256"]

    def save(self, name, value):
        with StateStore(self.root / name) as store:
            store.save(value)

    def test_keeps_running_copy_and_archives_before_reset(self):
        reconcile(self.root, self.options, self.fingerprint)
        self.assertEqual(inspect(self.root)["phase"], "idle")
        with StateStore(self.root / "copy") as copy:
            self.assertEqual(copy.load(), IDLE)
        archive = self.root / f"recovered-{self.fingerprint}.json"
        self.assertEqual(json.loads(archive.read_text()), {"job": self.job, "copy": self.copy})
        self.assertEqual(archive.stat().st_mode & 0o777, 0o600)
        self.service.start.assert_not_called()
        self.service.configuration.save.assert_not_called()

    def test_wrong_fingerprint_or_old_volume_during_late_phase_is_refused(self):
        with self.assertRaisesRegex(ValueError, "fingerprint"):
            reconcile(self.root, self.options, "0" * 64)
        self.service.active_directory.return_value = "/original"
        with self.assertRaisesRegex(ValueError, "unconfirmed"):
            reconcile(self.root, self.options, self.fingerprint)
        self.assertEqual(inspect(self.root)["phase"], "uncertain")
        self.service.start.assert_not_called()

    def test_keeps_proved_original_before_switch(self):
        self.save("job", {**self.job, "last_phase": "verified"})
        self.service.configuration.load.return_value = {"data_directory": "/original"}
        self.service.active_directory.return_value = "/original"
        reconcile(self.root, self.options, inspect(self.root)["sha256"])
        self.assertEqual(inspect(self.root)["phase"], "idle")
        self.service.start.assert_not_called()

    def test_switch_interrupted_before_persisting_selection_keeps_proved_source(self):
        self.save("job", {**self.job, "last_phase": "switching"})
        self.service.configuration.load.return_value = {"data_directory": "/original"}
        self.service.active_directory.return_value = "/original"
        reconcile(self.root, self.options, inspect(self.root)["sha256"])
        self.assertEqual(inspect(self.root)["phase"], "idle")
        self.service.configuration.save.assert_not_called()

    def test_interrupted_archive_retry_preserves_original_copy_record(self):
        from storage_reconcile import archive

        archive(self.root, self.fingerprint, self.job, self.copy)
        self.save("copy", IDLE)
        reconcile(self.root, self.options, self.fingerprint)
        path = self.root / f"recovered-{self.fingerprint}.json"
        self.assertEqual(json.loads(path.read_text())["copy"], self.copy)

    def test_intent_and_partial_copy_keep_source(self):
        self.save("job", {**self.job, "last_phase": "intent"})
        partial = {"schema": 1, "phase": "copying", "candidate": self.candidate}
        self.save("copy", partial)
        self.service.configuration.load.return_value = {"data_directory": "/original"}
        self.service.active_directory.return_value = "/original"
        fingerprint = inspect(self.root)["sha256"]
        reconcile(self.root, self.options, fingerprint)
        archive = self.root / f"recovered-{fingerprint}.json"
        self.assertEqual(json.loads(archive.read_text())["copy"], partial)
        self.service.start.assert_not_called()

    def test_inspect_cli_requires_no_site_adapter(self):
        import subprocess
        import sys

        command = [sys.executable, str(Path(__file__).with_name("storage_install.py")),
                   "inspect", str(self.root)]
        result = subprocess.run(command, check=True, capture_output=True, text=True, timeout=5)
        self.assertEqual(json.loads(result.stdout)["sha256"], self.fingerprint)
