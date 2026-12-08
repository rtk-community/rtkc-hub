"""Linux cooperative dataset leases, provisioned explicitly, never auto-recreated.

Every producer must retain a shared lease for its complete writing lifetime.
Maintenance needs the exclusive lease AND an independent clean-stop proof for DBs.
A lease alone does not establish that uncooperative writers are absent.
"""
import fcntl
import os
import re
import stat

from storage_copy import open_directory


def _name(dataset):
    if not isinstance(dataset, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", dataset):
        raise ValueError("registered dataset identifier required")
    return dataset + ".lock"


def _private(info):
    if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid()
            or stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1):
        raise ValueError("private owned ordinary lock required")


def provision(directory, dataset):
    """Installation only: fail if an entry already exists; never replace a lock."""
    parent = open_directory(directory)
    try:
        fd = os.open(_name(dataset), os.O_WRONLY | os.O_CREAT | os.O_EXCL
                     | os.O_NOFOLLOW, 0o600, dir_fd=parent)
        try:
            _private(os.fstat(fd))
            os.fsync(fd)
        finally:
            os.close(fd)
        os.fsync(parent)
    finally:
        os.close(parent)


class DatasetLease:
    def __init__(self, directory, dataset, *, maintenance=False):
        if type(maintenance) is not bool:
            raise ValueError("explicit lease mode required")
        self.directory, self.name = directory, _name(dataset)
        self.parent = self.fd = None
        try:
            self.parent = open_directory(directory)
            self.parent_identity = os.fstat(self.parent)
            self.fd = os.open(self.name, os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK,
                              dir_fd=self.parent)
            _private(os.fstat(self.fd))
            self.identity = os.fstat(self.fd)
            mode = fcntl.LOCK_EX if maintenance else fcntl.LOCK_SH
            fcntl.flock(self.fd, mode | fcntl.LOCK_NB)
            self.verify()
        except BaseException:
            self.close()
            raise

    def verify(self):
        """Recheck before each bounded write/bascule, including parent replacement."""
        if self.fd is None:
            raise ValueError("lease closed")
        fresh = open_directory(self.directory)
        try:
            info = os.fstat(fresh)
            if (info.st_dev, info.st_ino) != (self.parent_identity.st_dev,
                                            self.parent_identity.st_ino):
                raise ValueError("lease directory replaced")
            current = os.stat(self.name, dir_fd=fresh, follow_symlinks=False)
            _private(current)
            if (current.st_dev, current.st_ino) != (self.identity.st_dev,
                                                   self.identity.st_ino):
                raise ValueError("dataset lease replaced")
        finally:
            os.close(fresh)

    def close(self):
        # Never unlink: waiters and existing producers must retain the same inode.
        for field in ("fd", "parent"):
            fd = getattr(self, field)
            if fd is not None:
                os.close(fd)
                setattr(self, field, None)

    def __enter__(self):
        self.verify()
        return self

    def __exit__(self, *args):
        self.close()


class ProducerLease:
    """Enter through the gate, then keep the shared dataset lock for all writes."""
    def __init__(self, directory, dataset):
        if dataset == "maintenance-gate":
            raise ValueError("reserved gate identifier")
        self.lease = None
        with DatasetLease(directory, "maintenance-gate"):
            self.lease = DatasetLease(directory, dataset)

    def __enter__(self):
        self.lease.verify()
        return self.lease

    def __exit__(self, *args):
        self.lease.close()


class MaintenanceGate:
    """Block new writers first; stop old writers before taking data exclusivity.

Lifecycle callbacks are installation code, not browser commands. All acquired
locks stay held through copy/switch. Never releases the data lease before the gate.
"""
    def __init__(self, directory):
        self.directory = directory
        self.gate = DatasetLease(directory, "maintenance-gate", maintenance=True)
        self.leases = []

    def stopped_dataset(self, dataset):
        self.gate.verify()
        if dataset == "maintenance-gate":
            raise ValueError("reserved gate identifier")
        lease = DatasetLease(self.directory, dataset, maintenance=True)
        self.leases.append(lease)
        return lease

    def __enter__(self):
        return self

    def __exit__(self, *args):
        for lease in reversed(self.leases):
            lease.close()
        self.gate.close()
