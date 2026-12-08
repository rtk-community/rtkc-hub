"""Bounded TLS health endpoint. No launch/stop/configuration API is exposed.

The caller supplies HealthResponder backed by actual owned-job observations.
At most eight admitted connections, a total five-second request deadline and
8KiB header/body budgets. No request, authentication or raw exception logging.
"""
import json
import socket
import socketserver
import ssl
import threading
import time
from controller import Refused
from health_protocol import canonical


class HealthServer(socketserver.ThreadingTCPServer):
    daemon_threads=True
    request_queue_size=8
    allow_reuse_address=False

    def __init__(self,address,context,responder,connections=8,deadline_seconds=5):
        if not isinstance(context,ssl.SSLContext) or context.protocol!=ssl.PROTOCOL_TLS_SERVER:
            raise Refused('TLS server context required')
        if type(connections) is not int or not 1<=connections<=8:
            raise Refused('connection budget must be1..8')
        if type(deadline_seconds) not in (int,float) or not 0<deadline_seconds<=5:
            raise Refused('request deadline must be0..5 seconds')
        self.context,self.responder=context,responder
        self.deadline_seconds=deadline_seconds
        self.slots=threading.BoundedSemaphore(connections)
        self.observers=threading.BoundedSemaphore(connections)
        self.metrics_lock=threading.Lock()
        self.metrics={'accepted':0,'refused_busy':0,'success':0,'refused':0}
        super().__init__(address,Handler)

    def count(self,name):
        with self.metrics_lock:self.metrics[name]+=1

    def process_request(self,request,address):
        if not self.slots.acquire(blocking=False):
            self.count('refused_busy');request.close();return
        self.count('accepted')
        try:super().process_request(request,address)
        except BaseException:self.slots.release();raise

    def process_request_thread(self,request,address):
        try:super().process_request_thread(request,address)
        finally:self.slots.release()

    def handle_error(self,request,address):
        self.count('refused')

    def observe(self,message,deadline):
        # A stuck local observer must not hold client sockets past their deadline.
        # Its daemon thread remains counted until completion, so no unbounded queue
        # or replacement threads can accumulate when all observers are stuck.
        if not self.observers.acquire(blocking=False):raise Refused('health observer busy')
        done=threading.Event();result=[]
        def run():
            try:result.append(self.responder.respond(message))
            except Exception:result.append(None)
            finally:self.observers.release();done.set()
        try:threading.Thread(target=run,daemon=True).start()
        except BaseException:self.observers.release();raise
        if not done.wait(max(0,deadline-time.monotonic())) or not result or result[0] is None:
            raise Refused('health snapshot unavailable within deadline')
        return result[0]


class Handler(socketserver.BaseRequestHandler):
    def handle(self):
        deadline=time.monotonic()+self.server.deadline_seconds
        self.request.settimeout(self.server.deadline_seconds)
        stream=None
        try:
            stream=self.server.context.wrap_socket(self.request,server_side=True)
            self.read_request(stream,deadline)
        except (OSError,ValueError,TypeError,Refused,RecursionError):
            self.server.count('refused')
            # Identical bounded response; no authentication detail or request reflection.
            if stream:
                try:
                    stream.settimeout(max(.001,min(.1,deadline-time.monotonic())))
                    stream.sendall(b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
                except OSError:pass
        finally:
            if stream:stream.close()

    @staticmethod
    def receive(stream,deadline,size):
        remaining=deadline-time.monotonic()
        if remaining<=0:raise Refused('request deadline exceeded')
        stream.settimeout(remaining)
        data=stream.recv(size)
        if not data:raise Refused('incomplete request')
        return data

    def read_request(self,stream,deadline):
        data=bytearray()
        while b'\r\n\r\n' not in data:
            data.extend(self.receive(stream,deadline,min(1024,8193-len(data))))
            if len(data)>8192:raise Refused('header budget exceeded')
        header,body=bytes(data).split(b'\r\n\r\n',1)
        lines=header.decode('ascii').split('\r\n')
        if lines[0]!='POST /v1/health/challenge HTTP/1.1' or len(lines)>33:
            raise Refused('health endpoint only')
        fields={}
        for line in lines[1:]:
            if ':' not in line:raise Refused('invalid header')
            name,value=line.split(':',1)
            if (not name or not all(c.isascii() and (c.isalnum() or c=='-') for c in name)
                    or name.lower() in fields or any(ord(c)<32 and c!='\t' for c in value)):
                raise Refused('invalid or duplicate header')
            fields[name.lower()]=value.strip()
        length=fields.get('content-length','')
        if (not length.isascii() or not length.isdecimal() or len(length)>4
                or not 1<=int(length)<=8192 or 'transfer-encoding' in fields
                or fields.get('content-type')!='application/json' or not fields.get('host')):
            raise Refused('bounded JSON body required')
        size=int(length)
        if len(body)>size:raise Refused('multiple requests refused')
        while len(body)<size:body+=self.receive(stream,deadline,size-len(body))
        result=self.server.observe(json.loads(body),deadline)
        raw=canonical(result)
        if len(raw)>8192 or time.monotonic()>deadline:raise Refused('response budget exceeded')
        stream.settimeout(max(.001,deadline-time.monotonic()))
        stream.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: '+str(len(raw)).encode()+b'\r\n\r\n'+raw)
        self.server.count('success')
