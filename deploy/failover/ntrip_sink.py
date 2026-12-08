"""Owned NTRIP2 TLS upload destination; framing follows the request, not reply prefixes.

The trusted Hub supervisor chooses endpoint and credentials. No retry after an
uncertain write. The worker never receives this caster credential.
"""
import base64
import ipaddress
import re
import socket
import ssl
import time
from controller import Refused


class NtripSink:
    def __init__(self, stream):
        if (not isinstance(stream, ssl.SSLSocket) or stream.context.verify_mode!=ssl.CERT_REQUIRED
                or not stream.context.check_hostname or not stream.getpeercert()):
            raise Refused('authenticated TLS stream required')
        self.stream=stream

    @classmethod
    def connect(cls,address,port,ca_file,mountpoint,username,password):
        address=str(ipaddress.ip_address(address))
        if type(port) is not int or not 1<=port<=65535:raise Refused('caster port refused')
        if any(not isinstance(x,str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',x) for x in (mountpoint,username)):
            raise Refused('dedicated caster identity required')
        if not isinstance(password,str) or not 16<=len(password)<=256 or any(ord(c)<33 or ord(c)>126 for c in password):
            raise Refused('private caster credential required')
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.minimum_version=ssl.TLSVersion.TLSv1_2
        context.load_verify_locations(cafile=ca_file)
        raw=stream=None
        deadline=time.monotonic()+5
        try:
            raw=socket.create_connection((address,port),timeout=1)
            stream=context.wrap_socket(raw,server_hostname=address);raw=None
            host=f'[{address}]' if ':' in address else address
            authorization=base64.b64encode((username+':'+password).encode()).decode()
            request=(f'POST /{mountpoint} HTTP/1.1\r\nHost: {host}:{port}\r\n'
                     f'Ntrip-Version: Ntrip/2.0\r\nAuthorization: Basic {authorization}\r\n'
                     'Transfer-Encoding: chunked\r\nContent-Type: gnss/data\r\n\r\n').encode()
            stream.sendall(request)
            response=bytearray()
            while not response.endswith(b'\r\n\r\n'):
                remaining=deadline-time.monotonic()
                if remaining<=0 or len(response)>=8192:raise Refused('caster handshake budget exceeded')
                stream.settimeout(min(1,remaining))
                byte=stream.recv(1)
                if not byte:raise Refused('caster closed during handshake')
                response.extend(byte)
            lines=bytes(response).split(b'\r\n')
            if not re.fullmatch(rb'HTTP/1\.[01] 200(?: [\x20-\x7e]*)?',lines[0]):
                raise Refused('caster did not accept NTRIP2 upload')
            fields={}
            for line in lines[1:-2]:
                if b':' not in line:raise Refused('caster response header refused')
                name,value=line.split(b':',1);name=name.lower();value=value.strip()
                if not re.fullmatch(rb'[a-z0-9-]+',name) or name in fields or any(c<32 or c>126 for c in value):
                    raise Refused('caster response header refused')
                fields[name]=value
            if fields.get(b'content-length',b'0')!=b'0' or b'transfer-encoding' in fields:
                raise Refused('unexpected caster response body')
            return cls(stream)
        except Exception:
            if stream is not None:stream.close()
            if raw is not None:raw.close()
            raise Refused('caster TLS upload refused') from None

    def sendall(self,payload):
        if not isinstance(payload,bytes) or not 0<len(payload)<=4096:
            raise Refused('bounded caster payload required')
        self.stream.sendall(f'{len(payload):x}\r\n'.encode()+payload+b'\r\n')
    def fileno(self):return self.stream.fileno()
    def settimeout(self,value):self.stream.settimeout(value)
    def getpeername(self):return self.stream.getpeername()
    def shutdown(self,how):self.stream.shutdown(how)
    def close(self):self.stream.close()
