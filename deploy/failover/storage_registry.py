"""Private dataset registry with fresh Linux filesystem/device evidence.

The StateStore is explicitly provisioned by the installation. Browser requests
only select registered IDs. This supplies registry/resolve, not lifecycle control.
"""
import os
from pathlib import Path
import re

from storage_copy import open_directory


def identifier(value):
    return isinstance(value, str) and re.fullmatch(r"[A-Za-z0-9_-]{1,64}", value)


def ordinary_path(value):
    return (isinstance(value, str) and len(value) <= 4096 and "\0" not in value
            and value.startswith("/") and value != "/" and os.path.normpath(value) == value
            and not any(p in (".", "..") for p in value.split("/")))


def filesystem(path):
    fd = open_directory(path)
    try:
        info = os.fstat(fd)
        fs = os.fstatvfs(fd)
        return {"device": info.st_dev, "inode": info.st_ino,
                "writable": not bool(fs.f_flag & os.ST_RDONLY),
                "free_bytes": fs.f_bavail * fs.f_frsize}
    finally:
        os.close(fd)


def linux_device(device):
    """Conservative SSD proof: NVMe or ATA with rotational=0 and diskseq.

USB bridges, RAID, network/overlay filesystems and missing evidence stay unknown.
No SMART query, mount, write or receiver access is performed.
"""
    node = Path(f"/sys/dev/block/{os.major(device)}:{os.minor(device)}").resolve(strict=True)
    if (node / "partition").exists():
        node = node.parent
    if (node / "queue/rotational").read_text().strip() != "0":
        raise ValueError("SSD not proved")
    parts = node.parts
    if any(p.startswith("usb") for p in parts):
        raise ValueError("USB media identity not proved")
    if not (node.name.startswith("nvme") or any(re.fullmatch(r"ata[0-9]+", p) for p in parts)):
        raise ValueError("supported SSD bus not proved")
    generation = (node / "diskseq").read_text().strip()
    if not generation.isdecimal() or int(generation) < 1:
        raise ValueError("device generation unavailable")
    boot = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    if not re.fullmatch(r"[a-f0-9-]{36}", boot):
        raise ValueError("boot identity unavailable")
    return {"kind": "ssd", "generation": generation, "boot": boot}


class StorageRegistry:
    def __init__(self, store):
        self.store = store

    def document(self):
        doc = self.store.load()
        if (not isinstance(doc, dict) or set(doc) != {"schema", "revision", "datasets", "targets"}
                or type(doc["schema"]) is not int or doc["schema"] != 1
                or type(doc["revision"]) is not int or doc["revision"] < 1):
            raise ValueError("registry schema invalid")
        for group in ("datasets", "targets"):
            values = doc[group]
            if not isinstance(values, dict) or not 1 <= len(values) <= 128:
                raise ValueError("registry size invalid")
            for key, path in values.items():
                if not identifier(key) or not ordinary_path(path):
                    raise ValueError("registry entry invalid")
            paths = [os.path.normpath(p) for p in values.values()]
            for i, first in enumerate(paths):
                for second in paths[i + 1:]:
                    if os.path.commonpath((first, second)) in (first, second):
                        raise ValueError("overlapping registered paths")
        return doc

    def resolve(self, dataset, target):
        if not identifier(dataset) or not identifier(target):
            raise ValueError("registered IDs required")
        doc = self.document()
        source, destination = doc["datasets"][dataset], doc["targets"][target]
        if os.path.commonpath((source, destination)) in (source, destination):
            raise ValueError("overlapping source and target")
        src, dst = filesystem(source), filesystem(destination)
        if src["device"] == dst["device"] or not dst["writable"]:
            raise ValueError("distinct writable destination required")
        media = linux_device(dst["device"])
        # Volatile capacity is intentionally excluded from selection identity:
        # storage_copy checks actual capacity again immediately before copying.
        return {"source": source, "destination": destination, "target_kind": media["kind"],
                "writable": True, "registry_revision": doc["revision"],
                "source_identity": [src["device"], src["inode"]],
                "target_identity": [dst["device"], dst["inode"]],
                "device_generation": media["generation"], "boot_identity": media["boot"]}

    def registry(self):
        doc = self.document()
        targets = []
        for key, path in doc["targets"].items():
            try:
                dst = filesystem(path)
                media = linux_device(dst["device"])
                if dst["writable"]:
                    targets.append({"id": key, "kind": media["kind"],
                                    "free_bytes": dst["free_bytes"]})
            except (OSError, ValueError):
                # Unknown or removed disks are not offered as writable SSDs.
                continue
        return {"datasets": [{"id": key} for key in doc["datasets"]], "targets": targets}
