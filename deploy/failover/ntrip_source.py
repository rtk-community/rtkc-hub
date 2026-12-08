"""Local-only NTRIP2 POST ingress for one generation-owned Ginan source.

The supervisor supplies a per-job credential and pinned OutputClient factory.
No destination, worker identity or generation is accepted from the HTTP request.
This adapter does not launch an engine or retry partially delivered data.
"""
import base64
import hmac
import re
import socket
import socketserver
import threading
import time
from controller import Refused


class Reader:
    def __init__(self, stream): self.stream, self.buffer = stream, bytearray()
    def fill(self, deadline):
        remaining=deadline-time.monotonic()
        if remaining<=0: raise Refused('source deadline exceeded')
        self.stream.settimeout(remaining)
        chunk=self.stream.recv(4096)
        if not chunk: raise Refused('source ended')
        self.buffer.extend(chunk)
    def line(self, maximum, deadline):
        while b'\r\n' not in self.buffer:
            if len(self.buffer)>maximum: raise Refused('source line budget exceeded')
            self.fill(deadline)
        offset=self.buffer.index(b'\r\n')
        if offset>maximum: raise Refused('source line budget exceeded')
        result=bytes(self.buffer[:offset]);del self.buffer[:offset+2]
        return result
    def exact(self, count, deadline):
        while len(self.buffer)<count:self.fill(deadline)
        result=bytes(self.buffer[:count]);del self.buffer[:count]
        return result


class NtripSource(socketserver.ThreadingTCPServer):
    daemon_threads=True
    allow_reuse_address=False
    request_queue_size=1
    def __init__(self, address, mountpoint, username, password, client_factory):
        if address[0]!='127.0.0.1': raise Refused('source must bind IPv4 loopback only')
        if not isinstance(mountpoint,str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',mountpoint):
            raise Refused('local source mountpoint required')
        if (not isinstance(username,str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',username)
                or not isinstance(password,str) or not 16<=len(password)<=256
                or any(ord(c)<33 or ord(c)>126 for c in password)):
            raise Refused('dedicated per-job source credentials required')
        self.mountpoint, self.client_factory=mountpoint,client_factory
        self.authorization=b'Basic '+base64.b64encode((username+':'+password).encode())
        self.slot=threading.BoundedSemaphore(1)
        self.lock=threading.Lock();self.active=None;self.closing=False
        super().__init__(address,SourceHandler)
    def process_request(self,request,address):
        if not self.slot.acquire(blocking=False):
            request.close();return
        with self.lock:
            if self.closing:
                self.slot.release();request.close();return
            self.active=request
        try:super().process_request(request,address)
        except BaseException:
            with self.lock:self.active=None
            self.slot.release();raise
    def process_request_thread(self,request,address):
        try:super().process_request_thread(request,address)
        finally:
            with self.lock:self.active=None
            self.slot.release()
    def handle_error(self,*args):pass  # Never print credentials or peer input.
    def server_close(self):
        with self.lock:
            self.closing=True
            if self.active is not None:
                try:self.active.shutdown(socket.SHUT_RDWR)
                except OSError:pass
                self.active.close()
        super().server_close()


class SourceHandler(socketserver.BaseRequestHandler):
    def handle(self):
        client=None;accepted=False
        try:
            reader=Reader(self.request);deadline=time.monotonic()+5
            first=reader.line(1024,deadline)
            if first!=f'POST /{self.server.mountpoint} HTTP/1.1'.encode():
                raise Refused('NTRIP2 POST required')
            fields={};used=len(first)+2
            while True:
                line=reader.line(8192-used,deadline);used+=len(line)+2
                if used>8192:raise Refused('source headers too large')
                if not line:break
                if b':' not in line:raise Refused('invalid source header')
                key,value=line.split(b':',1);key=key.lower();value=value.strip()
                if (not re.fullmatch(rb'[a-z0-9-]+',key) or key in fields
                        or any(c<32 or c>126 for c in value)):
                    raise Refused('invalid or duplicate source header')
                fields[key]=value
            if (fields.get(b'transfer-encoding',b'').lower()!=b'chunked'
                    or b'content-length' in fields or b'expect' in fields
                    or not hmac.compare_digest(fields.get(b'authorization',b''),self.server.authorization)):
                raise Refused('source authentication or framing refused')
            client=self.server.client_factory()
            client.connect()  # Current generation must be admitted before local200.
            with self.server.lock:
                if self.server.closing:raise Refused('source closed during admission')
            self.request.settimeout(1)
            self.request.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n\r\n')
            accepted=True
            while True:
                # Bound each chunk, not the lifetime of a legitimately renewed stream.
                deadline=time.monotonic()+60
                size=reader.line(16,deadline)
                if not re.fullmatch(rb'[0-9a-fA-F]{1,8}',size):raise Refused('source chunk size refused')
                count=int(size,16)
                if count>65536:raise Refused('source chunk budget exceeded')
                if not count:
                    if reader.line(0,deadline)!=b'':raise Refused('source trailers refused')
                    break
                # Validate the entire chunk terminator before exposing its bytes.
                payload=reader.exact(count,deadline)
                if reader.exact(2,deadline)!=b'\r\n':raise Refused('source chunk terminator refused')
                for offset in range(0,len(payload),4096):
                    with self.server.lock:
                        if self.server.closing:raise Refused('source closed')
                        client.send(payload[offset:offset+4096])
        except Exception:
            if not accepted:
                try:
                    self.request.settimeout(1)
                    self.request.sendall(b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
                except OSError:pass
        finally:
            if client is not None:client.close()
