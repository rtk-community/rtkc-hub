"""Provision and run an opt-in storage controller under the client's Linux UID."""
import argparse
from contextlib import ExitStack, contextmanager
import importlib
import json
from pathlib import Path
import signal
import re
from threading import Event

from maintenance_jobs import StorageJob
from maintenance_service import MaintenanceService
from state import StateStore
from storage_lease import provision as provision_lease


def provision(root, datasets=()):
    if (len(datasets) > 128 or len(set(datasets)) != len(datasets)
            or any(not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", name)
                   or name == "maintenance-gate" for name in datasets)):
        raise ValueError("invalid storage dataset identifiers")
    # A fresh directory is required. Interrupted installations are inspected manually.
    root.mkdir(mode=0o700)
    leases = root / "leases"
    leases.mkdir(mode=0o700)
    for dataset in ("maintenance-gate", *datasets):
        provision_lease(str(leases), dataset)
    for name in ("job", "copy", "plans", "socket"):
        directory = root / name
        directory.mkdir(mode=0o700)
        if name in ("job", "copy"):
            with StateStore(directory) as store:
                store.save({"schema": 1, "phase": "idle"})


@contextmanager
def controller(root, adapter, *, postgres=None, postgres_services=None):
    with ExitStack() as stack:
        job = stack.enter_context(StateStore(root / "job"))
        copy = stack.enter_context(StateStore(root / "copy"))
        plans = stack.enter_context(StateStore(root / "plans"))
        job.load()
        copy.load()
        storage = StorageJob(job, copy, adapter, postgres=postgres,
                             postgres_services=postgres_services)
        yield stack.enter_context(MaintenanceService(
            None, root / "socket", storage, plans
        ))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("provision", "serve", "inspect", "reconcile"))
    parser.add_argument("root", type=Path)
    parser.add_argument("--adapter", help="trusted installation module exporting storage_options()")
    parser.add_argument("--dataset", action="append", default=[])
    parser.add_argument("--confirm-sha256", help="fingerprint from inspect")
    args = parser.parse_args()
    if not args.root.is_absolute():
        parser.error("absolute controller root required")
    if args.action == "provision":
        provision(args.root, args.dataset)
        return
    if args.action == "inspect":
        from storage_reconcile import inspect
        print(json.dumps(inspect(args.root)))
        return
    if not args.adapter:
        parser.error("an explicit installation adapter is required")
    if args.action == "reconcile" and not re.fullmatch(r"[a-f0-9]{64}", args.confirm_sha256 or ""):
        parser.error("confirm the journal fingerprint printed by inspect")
    options = importlib.import_module(args.adapter).storage_options()
    if args.action == "reconcile":
        from storage_reconcile import reconcile
        reconcile(args.root, options, args.confirm_sha256)
        return
    stop = Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    with controller(args.root, **options) as service:
        service.run(stop)


if __name__ == "__main__":
    main()
