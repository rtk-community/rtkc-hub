"""Pinned local deployment bridge. Never uses a shell or retries an operation.

An administrator-provided, independently qualified adapter owns the actual
database/service/fencing implementation. Missing adapters remain a refusal.
Only the harmless fixture executable is exercised by this module's tests.
"""
import json
import fcntl
# Valeurs Linux (fcntl.h) : certaines constructions de Python n'exposent pas ces constantes.
_F_ADD_SEALS=getattr(fcntl,'F_ADD_SEALS',1033)
_SEALS=(getattr(fcntl,'F_SEAL_SEAL',1)|getattr(fcntl,'F_SEAL_SHRINK',2)|getattr(fcntl,'F_SEAL_GROW',4)|getattr(fcntl,'F_SEAL_WRITE',8))
import hashlib
import math
import os
import selectors
import signal
import stat
import subprocess
import time
from controller import Refused
from owned_job import Manifest

OPERATIONS=frozenset(('observe','fence','verify_fence','promote_database','database_is_primary',
    'start_services','services_healthy','withdraw_address','stop_services','rewind_to_peer',
    'start_standby','database_is_standby','hub_is_authoritative','deny_outputs','compute_fence',
    'compute_start_cold','verify_products','allow_outputs'))


def unique_object(pairs):
    result={}
    for key,value in pairs:
        if key in result:raise Refused('duplicate adapter field')
        result[key]=value
    return result


class Runner:
    def __init__(self,executable,sha256,configuration,timeout=5):
        self.executable=None;self.configuration=None
        self.image_fd=None;self.config_fd=None
        if type(timeout) not in (int,float) or not math.isfinite(timeout) or not 0<timeout<=30:
            raise Refused('adapter timeout must be bounded')
        self.timeout=timeout
        try:
            self.executable=Manifest(executable)
            s=os.fstat(self.executable.fd)
            if (self.executable.sha256!=sha256 or s.st_uid not in (0,os.geteuid())
                    or stat.S_IMODE(s.st_mode)&0o022 or not stat.S_IMODE(s.st_mode)&0o100):
                raise Refused('pinned protected executable required')
            self.configuration=Manifest(configuration)
            s=os.fstat(self.configuration.fd)
            if s.st_uid!=os.geteuid() or stat.S_IMODE(s.st_mode)!=0o600:
                raise Refused('private adapter configuration required')
            self.image_fd=self._sealed(self.executable,0o500)
            self.config_fd=self._sealed(self.configuration,0o600)
        except BaseException:self.close();raise

    @staticmethod
    def _sealed(manifest,mode):
        raw=os.pread(manifest.fd,1048577,0)
        if hashlib.sha256(raw).hexdigest()!=manifest.sha256 or not manifest.unchanged():
            raise Refused('adapter changed before snapshot')
        fd=os.memfd_create('rtkc-adapter',os.MFD_CLOEXEC|os.MFD_ALLOW_SEALING)
        try:
            offset=0
            while offset<len(raw):offset+=os.write(fd,raw[offset:])
            os.fchmod(fd,mode)
            fcntl.fcntl(fd,_F_ADD_SEALS,_SEALS)
            os.lseek(fd,0,os.SEEK_SET)
            return fd
        except BaseException:os.close(fd);raise

    def call(self,operation,arguments=None):
        if operation not in OPERATIONS:raise Refused('adapter operation refused')
        if not self.executable.unchanged() or not self.configuration.unchanged():
            raise Refused('adapter identity changed')
        request=dict(schema=1,operation=operation,arguments={} if arguments is None else arguments,
                     configuration_file=f'/proc/self/fd/{self.config_fd}')
        raw=json.dumps(request,separators=(',',':'),allow_nan=False).encode()+b'\n'
        if len(raw)>4096:raise Refused('adapter request too large')
        process=None;response=bytearray();deadline=time.monotonic()+self.timeout
        try:
            process=subprocess.Popen([f'/proc/self/fd/{self.image_fd}'],
                pass_fds=(self.image_fd,self.config_fd),start_new_session=True,
                stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,
                cwd='/',env={'PATH':'/usr/bin:/bin','LANG':'C.UTF-8'})
            process.stdin.write(raw);process.stdin.close()
            with selectors.DefaultSelector() as selector:
                selector.register(process.stdout,selectors.EVENT_READ)
                while selector.get_map():
                    remaining=deadline-time.monotonic()
                    if remaining<=0:raise Refused('adapter deadline exceeded')
                    for key,_ in selector.select(remaining):
                        chunk=os.read(key.fileobj.fileno(),4096)
                        if not chunk:selector.unregister(key.fileobj);continue
                        response.extend(chunk)
                        if len(response)>65536:raise Refused('adapter response too large')
            # Observe exit without reaping: retain PID/group ownership until cleanup.
            while os.waitid(os.P_PID,process.pid,os.WEXITED|os.WNOHANG|os.WNOWAIT) is None:
                if time.monotonic()>=deadline:raise Refused('adapter deadline exceeded')
                time.sleep(.01)
        except Refused:raise
        except Exception:raise Refused('adapter execution failed') from None
        finally:
            if process is not None:
                # Only this newly owned process group. Never a persisted/unverified PID.
                try:os.killpg(process.pid,signal.SIGKILL)
                except ProcessLookupError:pass
                process.wait(timeout=2)
                if process.stdin and not process.stdin.closed:process.stdin.close()
                process.stdout.close()
        if process.returncode!=0:raise Refused('adapter unsuccessful')
        try:reply=json.loads(response,object_pairs_hook=unique_object)
        except Exception:raise Refused('adapter response refused') from None
        if (not isinstance(reply,dict) or set(reply)!={'schema','ok','result'}
                or type(reply['schema']) is not int or reply['schema']!=1 or reply['ok'] is not True):
            raise Refused('adapter response refused')
        return reply['result']

    def close(self):
        for name in ('image_fd','config_fd'):
            fd=getattr(self,name,None)
            if fd is not None:os.close(fd);setattr(self,name,None)
        for item in (self.executable,self.configuration):
            if item is not None:item.close()
    def __enter__(self):return self
    def __exit__(self,*args):self.close()


class DeploymentAdapter:
    def __init__(self,runner):self.runner=runner

    def observe(self):
        result=self.runner.call('observe')
        flags={'peer_healthy','gateway_ok','local_healthy','local_recovery','wal_replay_complete',
            'synchronous_history','private_files_match','peer_primary','local_stopped','same_database_system'}
        metrics={'replication_lag_seconds','file_sync_age_seconds'}
        if not isinstance(result,dict) or set(result)!=flags|metrics:
            raise Refused('complete deployment observation required')
        if any(type(result[k]) is not bool for k in flags):raise Refused('typed observation required')
        if any(result[k] is not None and (type(result[k]) not in (int,float)
                or not math.isfinite(result[k]) or result[k]<0) for k in metrics):
            raise Refused('bounded observation metrics required')
        return result

    def fence(self,peer,nonce):
        result=self.runner.call('fence',dict(peer=peer,nonce=nonce))
        if (not isinstance(result,dict) or result.get('isolated') is not True
                or result!={'peer':peer,'nonce':nonce,'isolated':True}):
            raise Refused('fresh independent isolation proof required')
        return result

    def verify_fence(self,peer,nonce):
        result=self.runner.call('verify_fence',dict(peer=peer,nonce=nonce))
        return (isinstance(result,dict) and result.get('isolated') is True
                and result=={'peer':peer,'nonce':nonce,'isolated':True})

    def __getattr__(self,name):
        allowed={'promote_database','database_is_primary','start_services','services_healthy',
            'withdraw_address','stop_services','rewind_to_peer','start_standby','database_is_standby'}
        if name not in allowed:raise AttributeError(name)
        def invoke():
            result=self.runner.call(name)
            if type(result) is not bool:raise Refused('typed adapter result required')
            if not result and name not in ('database_is_primary','database_is_standby','services_healthy'):
                raise Refused('deployment action not confirmed')
            return result
        return invoke


class ComputeAdapter:
    def __init__(self,runner):self.runner=runner
    def _boolean(self,operation,arguments=None,required=False):
        result=self.runner.call(operation,arguments)
        if type(result) is not bool or (required and not result):raise Refused('compute action not confirmed')
        return result
    def hub_is_authoritative(self):return self._boolean('hub_is_authoritative')
    def deny_outputs(self):return self._boolean('deny_outputs',required=True)
    def fence_worker(self,worker,nonce):
        result=self.runner.call('compute_fence',dict(worker=worker,nonce=nonce))
        if (not isinstance(result,dict) or result.get('stopped') is not True
                or result!={'worker':worker,'nonce':nonce,'stopped':True}):
            raise Refused('fresh worker isolation proof required')
        return result
    def start_cold(self,worker,generation,configuration_sha256,products_sha256):
        return self._boolean('compute_start_cold',dict(worker=worker,generation=generation,
            configuration_sha256=configuration_sha256,products_sha256=products_sha256),required=True)
    def verify_products(self,evidence):return self._boolean('verify_products',evidence)
    def allow_outputs(self,worker,generation):
        return self._boolean('allow_outputs',dict(worker=worker,generation=generation),required=True)
