import multiprocessing
import os
import pathlib
import tempfile
import unittest

from storage_lease import DatasetLease, provision, ProducerLease, MaintenanceGate


def child_writer(directory, ready, release):
    with DatasetLease(directory, "archives"):
        ready.set()
        release.wait(10)


class LeaseTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.path = pathlib.Path(self.temp.name)
        self.path.chmod(0o700)
        provision(str(self.path), "archives")

    def tearDown(self):
        self.temp.cleanup()

    def test_gate_blocks_start_before_existing_writer_is_stopped(self):
        provision(str(self.path), "maintenance-gate")
        writer = ProducerLease(str(self.path), "archives")
        with MaintenanceGate(str(self.path)) as maintenance:
            with self.assertRaises(BlockingIOError):
                ProducerLease(str(self.path), "archives")
            with self.assertRaises(BlockingIOError):
                maintenance.stopped_dataset("archives")
            writer.__exit__()
            maintenance.stopped_dataset("archives")
        with ProducerLease(str(self.path), "archives"):
            pass

    def test_real_process_writer_blocks_migration_then_releases(self):
        ctx = multiprocessing.get_context("spawn")
        ready, release = ctx.Event(), ctx.Event()
        child = ctx.Process(target=child_writer, args=(str(self.path), ready, release))
        child.start()
        try:
            self.assertTrue(ready.wait(5))
            with DatasetLease(str(self.path), "archives"):
                with self.assertRaises(BlockingIOError):
                    DatasetLease(str(self.path), "archives", maintenance=True)
            release.set()
            child.join(5)
            self.assertEqual(child.exitcode, 0)
            with DatasetLease(str(self.path), "archives", maintenance=True):
                with self.assertRaises(BlockingIOError):
                    DatasetLease(str(self.path), "archives")
        finally:
            release.set()
            if child.is_alive():
                child.kill()
                child.join(5)

    def test_crashed_process_releases_without_removing_inode(self):
        ctx = multiprocessing.get_context("spawn")
        ready, release = ctx.Event(), ctx.Event()
        child = ctx.Process(target=child_writer, args=(str(self.path), ready, release))
        child.start()
        try:
            self.assertTrue(ready.wait(5))
            inode = (self.path / "archives.lock").stat().st_ino
            child.kill()
            child.join(5)
            with DatasetLease(str(self.path), "archives", maintenance=True):
                self.assertEqual((self.path / "archives.lock").stat().st_ino, inode)
        finally:
            if child.is_alive():
                child.kill()
                child.join(5)

    def test_no_implicit_provision_or_replacement(self):
        with self.assertRaises(FileExistsError):
            provision(str(self.path), "archives")
        with self.assertRaises(FileNotFoundError):
            DatasetLease(str(self.path), "missing")
        for name in ("../archives", "", "x/y", "a" * 65):
            with self.assertRaises(ValueError):
                DatasetLease(str(self.path), name)

    def test_replaced_inode_refused(self):
        with DatasetLease(str(self.path), "archives") as lease:
            (self.path / "archives.lock").unlink()
            provision(str(self.path), "archives")
            with self.assertRaises(ValueError):
                lease.verify()

    def test_parent_replacement_refused(self):
        directory = self.path / "registry"
        directory.mkdir(mode=0o700)
        provision(str(directory), "archives")
        with DatasetLease(str(directory), "archives") as lease:
            directory.rename(self.path / "previous")
            directory.mkdir(mode=0o700)
            provision(str(directory), "archives")
            with self.assertRaises(ValueError):
                lease.verify()

    def test_links_and_permissions_refused(self):
        (self.path / "archives.lock").chmod(0o666)
        with self.assertRaises(ValueError):
            DatasetLease(str(self.path), "archives")
        (self.path / "archives.lock").chmod(0o600)
        os.link(self.path / "archives.lock", self.path / "alias.lock")
        with self.assertRaises(ValueError):
            DatasetLease(str(self.path), "archives")
        (self.path / "link.lock").symlink_to("archives.lock")
        with self.assertRaises(OSError):
            DatasetLease(str(self.path), "link")


if __name__ == "__main__":
    unittest.main()
