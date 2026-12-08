import copy
import unittest
from unittest.mock import patch

from storage_registry import StorageRegistry, filesystem, linux_device
import pathlib
import tempfile


class Store:
    def __init__(self):
        self.doc = {"schema": 1, "revision": 1,
                    "datasets": {"archives": "/source"}, "targets": {"ssd": "/target"}}
    def load(self):
        return copy.deepcopy(self.doc)


class RegistryTests(unittest.TestCase):
    def setUp(self):
        self.store = Store()
        self.registry = StorageRegistry(self.store)
        def fs(path):
            return {"device": 1 if path == "/source" else 2, "inode": 10,
                    "writable": True, "free_bytes": 1234}
        self.fs = patch("storage_registry.filesystem", side_effect=fs).start()
        self.media = patch("storage_registry.linux_device", return_value={
            "kind": "ssd", "generation": "19", "boot": "fixture"}).start()
        self.addCleanup(patch.stopall)

    def test_selection_bound_to_registry_and_device_generation(self):
        before = self.registry.resolve("archives", "ssd")
        self.media.return_value["generation"] = "20"
        self.assertNotEqual(before, self.registry.resolve("archives", "ssd"))
        self.store.doc["revision"] += 1
        self.assertEqual(self.registry.resolve("archives", "ssd")["registry_revision"], 2)

    def test_browser_sees_ids_and_capacity_not_paths(self):
        self.assertEqual(self.registry.registry(), {"datasets": [{"id": "archives"}],
                         "targets": [{"id": "ssd", "kind": "ssd", "free_bytes": 1234}]})

    def test_missing_media_not_offered(self):
        self.media.side_effect = FileNotFoundError()
        self.assertEqual(self.registry.registry()["targets"], [])
        with self.assertRaises(FileNotFoundError):
            self.registry.resolve("archives", "ssd")

    def test_same_device_and_readonly_refused(self):
        self.fs.side_effect = None
        self.fs.return_value = {"device": 1, "inode": 10, "writable": True, "free_bytes": 1}
        with self.assertRaises(ValueError):
            self.registry.resolve("archives", "ssd")
        self.fs.side_effect = [{"device": 1, "inode": 10},
                               {"device": 2, "inode": 11, "writable": False}]
        with self.assertRaises(ValueError):
            self.registry.resolve("archives", "ssd")

    def test_paths_and_ambiguous_registry_refused(self):
        for bad in ("/", "/source/../x", "relative", "/source/."):
            self.store.doc["targets"]["ssd"] = bad
            with self.assertRaises(ValueError):
                self.registry.resolve("archives", "ssd")
        self.store.doc["targets"] = {"ssd": "/source/child"}
        with self.assertRaises(ValueError):
            self.registry.resolve("archives", "ssd")
        self.store.doc["targets"] = {"ssd": "/target", "other": "/target/"}
        with self.assertRaises(ValueError):
            self.registry.registry()

    def test_datasets_cannot_bypass_each_others_lock_by_overlap(self):
        self.store.doc["datasets"]["nested"] = "/source/child"
        with self.assertRaises(ValueError):
            self.registry.document()

    def test_linux_media_evidence_requires_generation_and_known_bus(self):
        with tempfile.TemporaryDirectory() as root:
            node = pathlib.Path(root) / "nvme0n1"
            (node / "queue").mkdir(parents=True)
            (node / "queue/rotational").write_text("0")
            (node / "diskseq").write_text("123")
            boot = pathlib.Path(root) / "boot"
            boot.write_text("12345678-1234-1234-1234-123456789abc")
            def route(path):
                return boot if path == "/proc/sys/kernel/random/boot_id" else node
            with patch("storage_registry.Path", side_effect=route):
                self.assertEqual(linux_device(2)["generation"], "123")
                (node / "diskseq").unlink()
                with self.assertRaises(FileNotFoundError):
                    linux_device(2)
                (node / "diskseq").write_text("123")
                (node / "queue/rotational").write_text("1")
                with self.assertRaises(ValueError):
                    linux_device(2)
                (node / "queue/rotational").write_text("0")
                unsupported = pathlib.Path(root) / "unknown"
                node.rename(unsupported);node = unsupported
                with self.assertRaises(ValueError):
                    linux_device(2)

    def test_real_directory_probe_and_symlink_refusal(self):
        # This test calls the real probe, not the patched registry lookup.
        with tempfile.TemporaryDirectory() as root:
            path = pathlib.Path(root);path.chmod(0o700)
            observed = filesystem(root)
            self.assertEqual(observed["device"], path.stat().st_dev)
            self.assertGreaterEqual(observed["free_bytes"], 0)
            (path / "link").symlink_to(path, target_is_directory=True)
            with self.assertRaises(OSError):
                filesystem(str(path / "link"))


if __name__ == "__main__":
    unittest.main()
