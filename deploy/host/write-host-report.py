"""Publish a host report atomically without opening its destination for writing."""
import os
import secrets
import stat
import sys


def publish(directory, name, payload):
    if name not in {"updates.json", "action-result.json", "action.log"}:
        raise ValueError("invalid report name")
    if not payload.strip():
        raise ValueError("empty host report")
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    temporary = ".host-report-" + secrets.token_hex(16)
    try:
        out = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL,
                      0o600, dir_fd=fd)
        try:
            with os.fdopen(out, "wb") as stream:
                stream.write(payload)
                stream.flush()
                os.fchmod(stream.fileno(), 0o644)
                os.fsync(stream.fileno())
            os.replace(temporary, name, src_dir_fd=fd, dst_dir_fd=fd)
            os.fsync(fd)
        finally:
            try:
                os.unlink(temporary, dir_fd=fd)
            except FileNotFoundError:
                pass
    finally:
        os.close(fd)


def take_request(directory):
    """Claim one request before reading it, so a later request is left alone."""
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    claimed = ".host-request-" + secrets.token_hex(16)
    try:
        try:
            os.rename("request", claimed, src_dir_fd=fd, dst_dir_fd=fd)
        except FileNotFoundError:
            return ""
        try:
            request = os.open(claimed, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW, dir_fd=fd)
            with os.fdopen(request, "rb") as stream:
                info = os.fstat(stream.fileno())
                if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
                    return ""
                raw = stream.read(129)
            if len(raw) > 128:
                return ""
            try:
                value = raw.decode("ascii").strip()
            except UnicodeDecodeError:
                return ""
            return value if value in {"upgrade", "prune", "hub-update", "reboot"} else ""
        finally:
            os.unlink(claimed, dir_fd=fd)
    finally:
        os.close(fd)


if __name__ == "__main__":
    if sys.argv[2] == "--take-request":
        print(take_request(sys.argv[1]))
    else:
        publish(sys.argv[1], sys.argv[2], sys.stdin.buffer.read())
