"""Private atomic controller state; Linux only, exclusive lock for controller lifetime."""
import fcntl
import json
import os
import secrets
import stat


class StateStore:
    def __init__(self, directory):
        self.fd = os.open('/', os.O_RDONLY | os.O_DIRECTORY)
        self.lock = None
        self.initialized = False
        try:
            for part in os.path.abspath(directory).split('/')[1:]:
                new = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=self.fd)
                os.close(self.fd)
                self.fd = new
            self._private(os.fstat(self.fd), directory=True)
            self.lock = os.open('controller.lock', os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600, dir_fd=self.fd)
            self._private(os.fstat(self.lock))
            fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.identity = os.fstat(self.lock)
        except BaseException:
            self.close()
            raise

    @staticmethod
    def _private(s, directory=False):
        kind = stat.S_ISDIR(s.st_mode) if directory else stat.S_ISREG(s.st_mode)
        if not kind or s.st_uid != os.geteuid() or stat.S_IMODE(s.st_mode) != (0o700 if directory else 0o600):
            raise ValueError('private owned ordinary storage required')
        if not directory and s.st_nlink != 1:
            raise ValueError('hard links refused')

    def _locked(self):
        s = os.stat('controller.lock', dir_fd=self.fd, follow_symlinks=False)
        self._private(s)
        if (s.st_dev, s.st_ino) != (self.identity.st_dev, self.identity.st_ino):
            raise ValueError('controller lock replaced')

    def load(self):
        self._locked()
        leaf = os.open('state.json', os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=self.fd)
        with os.fdopen(leaf, 'rb') as f:
            self._private(os.fstat(f.fileno()))
            raw = f.read(131073)
        if len(raw) > 131072:
            raise ValueError('state size exceeded')
        value = json.loads(raw)
        self.initialized = True
        return value

    def save(self, value, name='state.json'):
        """Atomic private write of `value` as `name` (state.json, or a sibling projection such as
        transitions.json written by the reporter)."""
        if name not in ('state.json', 'transitions.json'):
            raise ValueError('unknown state file')
        self._locked()
        raw = (json.dumps(value, allow_nan=False, separators=(',', ':')) + '\n').encode()
        if len(raw) > 131072:
            raise ValueError('state size exceeded')
        try:
            self._private(os.stat(name, dir_fd=self.fd, follow_symlinks=False))
        except FileNotFoundError:
            if self.initialized and name == 'state.json':
                raise ValueError('previous state removed')
        temporary = 'pending-' + secrets.token_hex(16)
        leaf = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=self.fd)
        try:
            with os.fdopen(leaf, 'wb') as f:
                self._private(os.fstat(f.fileno()))
                f.write(raw)
                f.flush()
                os.fsync(f.fileno())
            self._locked()
            os.replace(temporary, name, src_dir_fd=self.fd, dst_dir_fd=self.fd)
            os.fsync(self.fd)
            if name == 'state.json':
                self.initialized = True
        finally:
            try:
                os.unlink(temporary, dir_fd=self.fd)
            except FileNotFoundError:
                pass

    def close(self):
        if self.lock is not None:
            os.close(self.lock)
            self.lock = None
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()
