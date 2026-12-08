"""Read-only Linux observations for a child launched by this agent.

A pidfd pins process identity; a recycled PID cannot become a healthy worker.
This observes liveness and manifest identity, never GNSS convergence/accuracy.
No signal, device access, external command or receiver interaction occurs here.
"""
import hashlib
import os
from pathlib import Path
import select
import stat
import subprocess
import threading
from controller import Refused


def metadata(st):
    return (st.st_dev,st.st_ino,st.st_size,st.st_mtime_ns,st.st_ctime_ns)


class Manifest:
    def __init__(self,path):
        self.path=Path(path)
        self.fd=None
        if not self.path.is_absolute() or '..' in self.path.parts:
            raise Refused('absolute immutable manifest path required')
        directory=os.open('/',os.O_RDONLY|os.O_DIRECTORY)
        try:
            for component in self.path.parts[1:-1]:
                new=os.open(component,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=directory)
                os.close(directory);directory=new
            self.fd=os.open(self.path.name,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK,dir_fd=directory)
            before=os.fstat(self.fd)
            if not stat.S_ISREG(before.st_mode) or not 0<before.st_size<=1048576 or before.st_nlink!=1:
                raise Refused('ordinary bounded manifest required')
            raw=os.read(self.fd,1048577)
            self.identity=metadata(before)
            if len(raw)!=before.st_size or metadata(os.fstat(self.fd))!=self.identity:
                raise Refused('manifest changed while binding')
            self.sha256=hashlib.sha256(raw).hexdigest()
        except BaseException:
            self.close();raise
        finally:os.close(directory)

    def unchanged(self):
        if self.fd is None:return False
        try:
            # Reopen through no-follow parents to reject swapped directories/links.
            with Manifest(self.path) as current:
                return current.identity==self.identity and current.sha256==self.sha256
        except (OSError,Refused):return False

    def close(self):
        if self.fd is not None:os.close(self.fd);self.fd=None

    def __enter__(self):return self
    def __exit__(self,*args):self.close()


class OwnedJob:
    def __init__(self,worker,generation,process,configuration_manifest,products_manifest):
        if (not isinstance(process,subprocess.Popen) or process.poll() is not None
                or type(generation) is not int or generation<1 or not worker):
            raise Refused('live owned child and positive generation required')
        self.worker,self.generation,self.process=worker,generation,process
        self.lock=threading.Lock()
        self.pidfd=None;self.configuration=None;self.products=None
        try:
            self.pidfd=os.pidfd_open(process.pid,0)
            self.start=self._start()
            self.executable=metadata(os.stat(f'/proc/{process.pid}/exe'))
            self.configuration=Manifest(configuration_manifest)
            self.products=Manifest(products_manifest)
            if not self._alive():raise Refused('worker exited while binding')
        except BaseException:
            self.close();raise

    def _start(self):
        raw=Path(f'/proc/{self.process.pid}/stat').read_text()
        tail=raw[raw.rfind(')')+2:].split()
        if int(tail[1])!=os.getpid():raise Refused('worker is not this agent child')
        return int(tail[19])

    def _alive(self):
        if self.pidfd is None or select.select([self.pidfd],[],[],0)[0]:return False
        try:
            return (self._start()==self.start and self.process.poll() is None
                and metadata(os.stat(f'/proc/{self.process.pid}/exe'))==self.executable)
        except (OSError,Refused,ValueError,IndexError):return False

    def snapshot(self):
        with self.lock:
            alive=self._alive()
            inputs=(self.configuration is not None and self.products is not None
                and self.configuration.unchanged() and self.products.unchanged())
            return dict(worker=self.worker,generation=self.generation,healthy=alive,
                ready=bool(alive and inputs),configuration_sha256=self.configuration.sha256,
                products_sha256=self.products.sha256)

    def close(self):
        with self.lock:
            if self.pidfd is not None:os.close(self.pidfd);self.pidfd=None
            for manifest in (self.configuration,self.products):
                if manifest is not None:manifest.close()

    def __enter__(self):return self
    def __exit__(self,*args):self.close()
