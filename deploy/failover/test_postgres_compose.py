import json
import unittest
import tempfile
from pathlib import Path

from postgres_compose import ComposePostgres


class ComposeTests(unittest.TestCase):
    def test_only_registered_stopped_database_is_recreated(self):
        original = "a" * 64
        calls = []
        record = {"Id": original, "Config": {"Labels": {
            "com.docker.compose.project": "fixture",
            "com.docker.compose.service": "db",
        }}, "State": {"Status": "running"}}

        def run(args):
            calls.append(args)
            if "ps" in args:
                return original
            if "inspect" in args:
                return json.dumps([record])
            return ""

        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        base = str(Path(temporary.name) / "base.yml")
        adapter = ComposePostgres(run, "fixture", base, "/override.yml", original)
        candidate = "/copies/storage-copy-" + "b" * 32
        with self.assertRaises(ValueError):
            adapter.start(candidate)
        self.assertEqual(len(calls), 2)
        record["State"]["Status"] = "exited"
        self.assertTrue(adapter.start(candidate))
        self.assertEqual(calls[-1][-1], "db")
        self.assertIn("--no-deps", calls[-1])
        self.assertIn("/override.yml", calls[-1])
        self.assertTrue((Path(temporary.name) / ".postgres-copy-selected").is_file())
