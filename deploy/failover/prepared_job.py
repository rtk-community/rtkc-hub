"""Prepared standby observation without starting a second compute engine.

The owning agent must supply a bounded idle check for its managed job slot.
This is readiness of pinned inputs, not fencing of another host or GNSS proof.
"""
import math
import time
from controller import Refused
from health_protocol import digest
from owned_job import Manifest


class PreparedJob:
    def __init__(self, worker, generation, configuration, products,
                 configuration_sha256, products_sha256, idle_check, clock=time.monotonic):
        self.configuration = self.products = None
        self.closed = False
        if (not isinstance(worker, str) or not worker or len(worker)>64
                or type(generation) is not int or generation<1
                or not digest(configuration_sha256) or not digest(products_sha256)):
            raise Refused('prepared job identity required')
        self.worker, self.generation = worker, generation
        self.idle_check, self.clock = idle_check, clock
        self.configuration_sha256, self.products_sha256 = configuration_sha256, products_sha256
        try:
            self.configuration = Manifest(configuration)
            self.products = Manifest(products)
            if (self.configuration.sha256 != configuration_sha256
                    or self.products.sha256 != products_sha256):
                raise Refused('prepared input fingerprints differ from planned job')
        except BaseException:
            self.close()
            raise

    def snapshot(self):
        healthy = ready = False
        if not self.closed:
            try:
                start = self.clock()
                idle = self.idle_check()
                inputs = self.configuration.unchanged() and self.products.unchanged()
                end = self.clock()
                fresh = (all(type(t) in (int, float) and math.isfinite(t) for t in (start,end))
                         and 0 <= end-start <= 1)
                healthy = idle is True and fresh
                ready = healthy and inputs
            except Exception:
                pass  # Unknown agent/input state is never preparedness.
        return dict(worker=self.worker, generation=self.generation, healthy=healthy, ready=ready,
                    configuration_sha256=self.configuration_sha256, products_sha256=self.products_sha256)

    def close(self):
        self.closed = True
        for manifest in (self.configuration, self.products):
            if manifest is not None: manifest.close()
    def __enter__(self): return self
    def __exit__(self, *args): self.close()
