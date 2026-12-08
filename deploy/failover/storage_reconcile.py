"""Recover controller journals only after proving the registered cluster is already active."""

import json
import os
import re
from pathlib import Path

from maintenance_jobs import digest
from state import StateStore

IDLE = {"schema": 1, "phase": "idle"}
EARLY = {"intent", "verified"}
LATE = {"switching", "resuming"}


def inspect(root):
    with StateStore(root / "job") as store:
        state = store.load()
        return {"phase": state["phase"], "last_phase": state.get("last_phase"),
                "sha256": digest(state)}


def archive(root, fingerprint, job, copy):
    path = root / f"recovered-{fingerprint}.json"
    record = {"job": job, "copy": copy}
    try:
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    except FileExistsError:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(fd, "rb") as stream:
            StateStore._private(os.fstat(stream.fileno()))
            previous = json.loads(stream.read(263169))
        if previous != record and (copy != IDLE or previous.get("job") != job):
            raise ValueError("recovery record differs from current journals")
    else:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(record, stream, allow_nan=False)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
    parent = os.open(root, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(parent)
    finally:
        os.close(parent)


def reconcile(root, options, fingerprint):
    with StateStore(root / "job") as job_store, StateStore(root / "copy") as copy_store:
        job, copy = job_store.load(), copy_store.load()
        if digest(job) != fingerprint or job.get("schema") != 1:
            raise ValueError("recovery fingerprint changed")
        phase = job.get("last_phase") if job["phase"] == "uncertain" else job["phase"]
        if phase not in EARLY | LATE:
            raise ValueError("no supported interrupted PostgreSQL operation")
        dataset, target = job["dataset"], job["target"]
        service = options.get("postgres_services", {}).get(dataset)
        if service is None:
            raise ValueError("registered PostgreSQL service required")
        adapter = options["adapter"]
        with adapter.exclusive(dataset):
            selection = adapter.resolve(dataset, target)
            selected = service.configuration.load()
            source_selected = selected == {"data_directory": selection["source"]}
            if phase in EARLY or (phase == "switching" and source_selected):
                expected = selection["source"]
            else:
                candidate = job.get("candidate")
                if not isinstance(candidate, str) or not re.fullmatch(r"storage-copy-[a-f0-9]{32}", candidate):
                    raise ValueError("interrupted operation has no verified candidate")
                if copy != IDLE and (copy.get("phase") != "verified_copy" or copy.get("candidate") != candidate):
                    raise ValueError("copy journal does not match the interrupted candidate")
                expected = str(Path(selection["destination"]) / candidate)
            control = service.control_for(expected)
            if (selected != {"data_directory": expected}
                    or service.active_directory() != expected
                    or not control.running()
                    or control.identity()["system_identifier"] != service.identifier
                    or adapter.healthy(dataset) is not True):
                raise ValueError("active PostgreSQL selection, identity or health unconfirmed")
            archive(root, fingerprint, job, copy)
            copy_store.save(IDLE)
            job_store.save(IDLE)
