"""Explicit assembly for the two-worker Ginan controller."""
import argparse
from contextlib import contextmanager
import importlib
from pathlib import Path
import signal
from threading import Event

from compute_monitor import ComputeMonitor
from compute_service import ComputeService
from controller import Refused
from ginan_controller import GinanController
from publishing import PublishingAdapter
from state import StateStore


class WorkerDeployment:
    """Use registered runtimes for cold launch and acknowledged isolation."""

    def __init__(self, runtimes, authority, withdraw, verify):
        self.runtimes = dict(runtimes)
        if len(self.runtimes) != 2 or any(
            runtime.slot.worker != worker for worker, runtime in self.runtimes.items()
        ):
            raise Refused("two registered Ginan runtimes required")
        self.hub_is_authoritative = authority
        self.deny_outputs = withdraw
        self.verify_products = verify

    def fence_worker(self, worker, nonce):
        if self.hub_is_authoritative() is not True:
            raise Refused("active Hub authority required")
        self.runtimes[worker].stop()
        return {"worker": worker, "nonce": nonce, "stopped": True}

    def start_cold(self, worker, generation, configuration_sha256, products_sha256):
        if self.hub_is_authoritative() is not True:
            raise Refused("active Hub authority required")
        self.runtimes[worker].start(generation, configuration_sha256, products_sha256)


def provision(directory):
    directory.mkdir(mode=0o700)
    with StateStore(directory) as store:
        store.save({
            "schema": 1, "kind": "ginan", "generation": 0,
            "worker": None, "phase": "idle",
        })


@contextmanager
def controller(directory, *, workers, deployment, gate, collector,
               gateway_check, evidence, failure_seconds=30):
    """The installation owns worker transports, authority and independent evidence."""
    with StateStore(directory) as store:
        publication = PublishingAdapter(deployment, gate)
        control = GinanController(
            workers, store, publication, failure_seconds=failure_seconds,
        )
        monitor = ComputeMonitor(control, collector, gateway_check)
        try:
            yield ComputeService(control, monitor, publication, evidence)
        finally:
            gate.deny()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("provision", "serve"))
    parser.add_argument("directory", type=Path)
    parser.add_argument("--adapter", help="trusted installation module with ginan_options()")
    parser.add_argument("--start", nargs=3, metavar=("WORKER", "CONFIG_SHA", "PRODUCTS_SHA"))
    args = parser.parse_args()
    if not args.directory.is_absolute():
        parser.error("absolute controller directory required")
    if args.action == "provision":
        if args.adapter or args.start:
            parser.error("provision only creates the journal")
        provision(args.directory)
        return
    if not args.adapter:
        parser.error("an explicit installation adapter is required")
    stop = Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    options = importlib.import_module(args.adapter).ginan_options()
    with controller(args.directory, **options) as service:
        if args.start:
            if service.controller.state["phase"] != "idle":
                raise Refused("explicit reconciliation required before initial start")
            service.controller.handover(*args.start)
        service.run(stop)


if __name__ == "__main__":
    main()
