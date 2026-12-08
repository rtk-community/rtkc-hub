"""Fresh health challenges for a pinned worker identity and job generation.

Per-worker keys are separate from NTRIP and Station pairing credentials. This
protocol authenticates a health assertion; it does not prove GNSS correctness.
Requests/responses have independent MAC domains and are never logged verbatim.
"""
import hashlib
import hmac
import ipaddress
import json
import math
import secrets
import ssl
import time
from controller import Refused
from dns_provider import Transport


def canonical(value):
    return json.dumps(value,sort_keys=True,separators=(',',':'),ensure_ascii=True,allow_nan=False).encode()


def valid_key(key):
    if not isinstance(key,bytes) or len(key)!=32:
        raise Refused('dedicated32-byte health key required')


def envelope(key, domain, payload):
    valid_key(key)
    return {'payload':payload,'mac':hmac.new(key,domain+b'\0'+canonical(payload),hashlib.sha256).hexdigest()}


def authenticated(key,domain,value):
    valid_key(key)
    if not isinstance(value,dict) or set(value)!={'payload','mac'} or not isinstance(value['payload'],dict):
        raise Refused('malformed health envelope')
    if len(canonical(value))>8192:raise Refused('health envelope too large')
    if not digest(value['mac']):
        raise Refused('health authentication refused')
    expected=envelope(key,domain,value['payload'])['mac']
    if not hmac.compare_digest(expected,value['mac']):raise Refused('health authentication refused')
    return value['payload']


def digest(value):
    return isinstance(value,str) and len(value)==64 and all(c in '0123456789abcdef' for c in value)


class HealthResponder:
    """Endpoint handler; snapshot must inspect the local owned process/job.

    The server must enforce body/time/rate limits before calling this handler.
    No state-changing operation is accepted here.
    """
    def __init__(self,worker,key,snapshot):
        valid_key(key)
        self.worker,self.key,self.snapshot=worker,key,snapshot

    def respond(self,message):
        q=authenticated(self.key,b'health-request-v1',message)
        if (set(q)!={'schema','worker','generation','nonce'} or type(q['schema']) is not int or q['schema']!=1
                or q['worker']!=self.worker or type(q['generation']) is not int or q['generation']<1
                or not digest(q['nonce'])):
            raise Refused('health challenge identity refused')
        s=self.snapshot()
        if (not isinstance(s,dict) or set(s)!={'worker','generation','healthy','ready','configuration_sha256','products_sha256'}
                or s['worker']!=self.worker or s['generation']!=q['generation'] or type(s['generation']) is not int
                or any(type(s[k]) is not bool for k in ('healthy','ready'))
                or not digest(s['configuration_sha256']) or not digest(s['products_sha256'])):
            raise Refused('current job snapshot unavailable')
        return envelope(self.key,b'health-response-v1',dict(s,schema=1,nonce=q['nonce']))


class HealthCollector:
    def __init__(self,worker,generation,key,request,monotonic=time.monotonic):
        valid_key(key)
        if type(generation) is not int or generation<1:raise Refused('positive job generation required')
        self.worker,self.generation,self.key=worker,generation,key
        self.request,self.clock=request,monotonic

    def probe(self):
        nonce=secrets.token_hex(32)
        q=dict(schema=1,worker=self.worker,generation=self.generation,nonce=nonce)
        start=self.clock()
        response=self.request(envelope(self.key,b'health-request-v1',q))
        end=self.clock()
        if any(type(x) not in (int,float) or not math.isfinite(x) for x in (start,end)) or not 0<=end-start<=5:
            raise Refused('health response is not fresh')
        p=authenticated(self.key,b'health-response-v1',response)
        if (set(p)!={'schema','worker','generation','nonce','healthy','ready','configuration_sha256','products_sha256'}
                or type(p['schema']) is not int or p['schema']!=1 or p['worker']!=self.worker or type(p['generation']) is not int
                or p['generation']!=self.generation or p['nonce']!=nonce
                or any(type(p[k]) is not bool for k in ('healthy','ready'))
                or not digest(p['configuration_sha256']) or not digest(p['products_sha256'])):
            raise Refused('health response identity refused')
        # Never return MAC/key/challenge or promote a transport error to a signed report.
        return {k:v for k,v in p.items() if k not in ('schema','nonce')} | {'report_verified':True}


class HealthHTTPS(Transport):
    """Pinned numeric worker endpoint, explicit CA, certificate verification.

    Uses the same bounded, no-proxy/no-redirect HTTP mechanism as DNS. Peer
    certificates must cover the configured IP address. No DNS rebinding.
    """
    def __init__(self,address,port,ca_file):
        ip=ipaddress.ip_address(address)
        if type(port) is not int or not 1<=port<=65535:raise Refused('invalid health port')
        self.base='https://'+('['+str(ip)+']' if ip.version==6 else str(ip))+':'+str(port)
        self.local_test=False
        self.context=ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        self.context.minimum_version=ssl.TLSVersion.TLSv1_2
        self.context.load_verify_locations(cafile=ca_file)

    def probe(self,message):
        return self.request('POST','/v1/health/challenge',{'Content-Type':'application/json'},canonical(message).decode())
