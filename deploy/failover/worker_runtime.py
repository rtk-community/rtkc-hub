"""Single owner for a durable worker slot, private job file and local source.

The deployment supplies bounded launch/isolation adapters and a generation-bound
OutputClient factory. This runtime never grants publication or bootstraps state.
"""
import hashlib
import json
import os
from pathlib import Path
import secrets
from controller import Refused
from job_source import JobSource
from owned_job import Manifest
from state import StateStore
from worker_slot import WorkerSlot


class WorkerRuntime:
    def __init__(self, worker, directory, launch, isolate, output_client_factory):
        self.directory=Path(directory)
        if not self.directory.is_absolute() or '..' in self.directory.parts:
            raise Refused('absolute private worker directory required')
        self.source=None;self.filename=None;self.closed=False
        self.template_filename=None;self.runtime_manifest=None
        self.client_factory=output_client_factory
        self.launch=launch
        self.store=StateStore(self.directory)
        try:self.slot=WorkerSlot(worker,self.store,self._launch,isolate)
        except BaseException:self.store.close();raise

    def _launch(self,worker,generation,configuration,products):
        if self.runtime_manifest is None or not self.runtime_manifest.unchanged():
            raise Refused('private runtime configuration changed')
        return self.launch(worker,generation,self.directory/self.filename,products)

    def _write(self,filename,raw):
        fd=os.open(filename,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,
                   0o600,dir_fd=self.store.fd)
        try:
            with os.fdopen(fd,'wb') as out:
                out.write(raw);out.flush();os.fsync(out.fileno())
            os.fsync(self.store.fd)
        except BaseException:
            os.unlink(filename,dir_fd=self.store.fd)
            raise

    def _cleanup(self):
        if self.source is not None:
            self.source.close();self.source=None
        if self.runtime_manifest is not None:
            self.runtime_manifest.close();self.runtime_manifest=None
        for attribute in ('filename','template_filename'):
            name=getattr(self,attribute)
            if name is not None:
                os.unlink(name,dir_fd=self.store.fd)
                os.fsync(self.store.fd)
                setattr(self,attribute,None)

    def prepare(self,generation,configuration,stream_label,products,products_sha256):
        with self.slot.lock:
            if (self.closed or self.slot.poisoned or self.slot.state['phase']!='idle'
                    or self.filename is not None or self.source is not None):
                raise Refused('idle owned runtime required')
            source=JobSource(self.slot.worker,generation,self.client_factory)
            self.source=source
            try:
                raw=source.configuration(configuration,stream_label)
                filename='job-'+secrets.token_hex(16)+'.json'
                self._write(filename,raw)
                self.filename=filename
                self.runtime_manifest=Manifest(self.directory/filename)
                # Logical identity is shared by both sites; private local routing
                # differs. Bind both, rather than comparing randomized credentials.
                template=(json.dumps(dict(configuration=configuration,stream_label=stream_label),
                          sort_keys=True,allow_nan=False,separators=(',', ':'))+'\n').encode()
                template_filename='template-'+secrets.token_hex(16)+'.json'
                self._write(template_filename,template)
                self.template_filename=template_filename
                self.slot.prepare(generation,self.directory/template_filename,products,
                                  hashlib.sha256(template).hexdigest(),products_sha256)
                return self.snapshot()
            except BaseException:
                source.close();self.source=None
                # If the durable intent is uncertain, preserve private evidence.
                if not self.slot.poisoned and self.slot.state['phase']=='idle':self._cleanup()
                raise

    def start(self,generation,configuration_sha256,products_sha256):
        with self.slot.lock:
            if self.closed or self.source is None:raise Refused('prepared runtime required')
            try:
                self.slot.start(generation,configuration_sha256,products_sha256)
                if not self.runtime_manifest.unchanged():
                    self.slot.poisoned=True
                    self.slot._record('blocked')
                    raise Refused('runtime configuration changed during launch')
            except BaseException:
                # Never leave a local upload listener usable after a failed start.
                self.source.close();self.source=None
                raise

    def snapshot(self):
        with self.slot.lock:
            if self.closed or self.source is None:raise Refused('worker source unavailable')
            report=self.slot.snapshot()
            if self.runtime_manifest is None or not self.runtime_manifest.unchanged():
                report['ready']=False
            return report

    def stop(self):
        with self.slot.lock:
            if self.closed:raise Refused('runtime closed')
            # Withdraw the local source BEFORE isolation and slot reuse.
            if self.source is not None:self.source.close();self.source=None
            self.slot.stop()
            self._cleanup()

    def close(self):
        if self.closed:return
        with self.slot.lock:
            # A failed isolation retains exclusive ownership for explicit retry.
            self.stop()
            self.slot.close()
            self.store.close()
            self.closed=True

    def __enter__(self):return self
    def __exit__(self,*args):self.close()
