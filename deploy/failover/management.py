"""Serialized local controller loop and Unix management socket (Linux).

No caller-supplied health/fencing evidence is accepted. Same-UID private socket,
bounded requests, explicit generation for mutations. Adapters and observation
collection must themselves enforce deadlines; this is not a hardware watchdog.
"""
import json
import math
import os
import socket
import struct
import time
from controller import Refused
from state import StateStore


class ControllerService:
    def __init__(self,controller,observe,directory,reporter,clock=time.monotonic):
        self.controller,self.observe,self.reporter,self.clock=controller,observe,reporter,clock
        self.directory=StateStore(directory) # Separate private management directory.
        self.socket=None;self.observation={};self.bound=False
        try:
            # Never unlink an unknown or stale socket silently.
            if 'control.sock' in os.listdir(self.directory.fd):
                raise Refused('management socket already exists; reconcile explicitly')
            self.socket=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM)
            self.socket.bind(f'/proc/self/fd/{self.directory.fd}/control.sock')
            self.bound=True
            os.chmod('control.sock',0o600,dir_fd=self.directory.fd)
            st=os.stat('control.sock',dir_fd=self.directory.fd,follow_symlinks=False)
            self.socket_identity=(st.st_dev,st.st_ino)
            self.socket.listen(8);self.socket.settimeout(.2)
        except BaseException:self.close();raise

    def fresh_observation(self):
        start=self.clock()
        observation=self.observe()
        end=self.clock()
        if (not isinstance(observation,dict)
                or any(type(t) not in (int,float) or not math.isfinite(t) for t in (start,end))
                or not 0<=end-start<=5):
            raise Refused('local observation unavailable or expired')
        self.observation=observation
        return observation

    def status(self):
        s=self.controller.status(self.observation)
        # No histories, free-form adapter errors, paths or secrets cross the socket.
        return dict(role=s['role'],generation=s['generation'],
            authority_revoked=s['local_authority_revoked'],
            replication_lag_seconds=s['replication_lag_seconds'])

    def dispatch(self,request):
        self.directory._locked()
        if not isinstance(request,dict) or request.get('command') not in ('status','promote','rejoin'):
            raise Refused('command refused')
        command=request['command']
        if command=='status':
            if set(request)!={'command'}:raise Refused('unexpected status fields')
            return self.status()
        if (set(request)!={'command','expected_generation'}
                or type(request['expected_generation']) is not int
                or request['expected_generation']!=self.controller.state['generation']):
            raise Refused('generation changed or request malformed')
        observation=self.fresh_observation()
        # The serialized service is the sole controller owner; no concurrent tick.
        if request['expected_generation']!=self.controller.state['generation']:
            raise Refused('generation changed during observation')
        if command=='promote':self.controller.promote(observation)
        else:self.controller.rejoin(observation)
        self.reporter.publish(self.controller,observation)
        return self.status()

    def handle(self,connection):
        connection.settimeout(1)
        try:
            _,uid,_=struct.unpack('3i',connection.getsockopt(socket.SOL_SOCKET,socket.SO_PEERCRED,12))
            if uid!=os.geteuid():raise Refused('local peer refused')
            raw=bytearray();deadline=time.monotonic()+1
            while b'\n' not in raw:
                left=deadline-time.monotonic()
                if left<=0:raise Refused('request expired')
                connection.settimeout(left)
                part=connection.recv(1025-len(raw))
                if not part:raise Refused('incomplete request')
                raw.extend(part)
                if len(raw)>1024:raise Refused('request too large')
            if raw.count(b'\n')!=1 or not raw.endswith(b'\n'):raise Refused('one request required')
            response=dict(ok=True,status=self.dispatch(json.loads(raw)))
        except Exception:
            response=dict(ok=False,error='operation_refused')
        payload=(json.dumps(response,allow_nan=False,separators=(',',':'))+'\n').encode()
        if len(payload)>4096:payload=b'{"ok":false,"error":"status_unavailable"}\n'
        try:
            connection.settimeout(1);connection.sendall(payload)
        except OSError:pass # Lost ACK: query status; never automatically repeat a mutation.

    def run(self,stop):
        next_cycle=None
        previous=None
        try:
            while not stop.is_set():
                now=self.clock()
                if type(now) not in (int,float) or not math.isfinite(now):
                    raise Refused('service clock unavailable')
                if next_cycle is None or now>=next_cycle or (previous is not None and now<previous):
                    try:observation=self.fresh_observation()
                    except Exception:observation={};self.observation={}
                    self.controller.tick(observation)
                    self.reporter.publish(self.controller,observation)
                    next_cycle=now+5
                previous=now
                try:connection,_=self.socket.accept()
                except socket.timeout:continue
                with connection:self.handle(connection)
        finally:
            # Do not leave an active node under an intentionally stopped controller.
            if self.controller.state['role']=='active':
                try:self.controller._withdraw('controller_service_stopped')
                finally:self.reporter.publish(self.controller,{})

    def close(self):
        if self.socket is not None:self.socket.close();self.socket=None
        if self.bound:
            try:
                st=os.stat('control.sock',dir_fd=self.directory.fd,follow_symlinks=False)
                if (st.st_dev,st.st_ino)==getattr(self,'socket_identity',None):
                    os.unlink('control.sock',dir_fd=self.directory.fd)
            except FileNotFoundError:pass
            self.bound=False
        self.directory.close()

    def __enter__(self):return self
    def __exit__(self,*args):self.close()
