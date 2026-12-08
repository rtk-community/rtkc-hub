"""Bounded DNS API updates. DNS is routing, never serving authority or fencing.

Only existing dedicated A/AAAA records are updated. No delete, zone discovery,
automatic retries, proxy environment, redirects or provider error bodies.
The caller must serialize writers and fence the former writer independently.
"""
import hashlib
import http.client
import ipaddress
import json
import os
import re
import ssl
import time
from urllib.parse import urlsplit, urlencode
from controller import Refused
from state import StateStore

ENDPOINTS = {
    'cloudflare': 'https://api.cloudflare.com/client/v4',
    'ovh-eu': 'https://eu.api.ovh.com/1.0',
    'ovh-ca': 'https://ca.api.ovh.com/1.0',
    'ovh-us': 'https://api.us.ovhcloud.com/1.0',
}


def private_credentials(path):
    """Read one small private JSON file, refusing symlinks in every component."""
    if not os.path.isabs(path) or '..' in path.split('/'):
        raise Refused('absolute credentials path required')
    parts=path.split('/')[1:]
    directory=os.open('/',os.O_RDONLY|os.O_DIRECTORY)
    try:
        for part in parts[:-1]:
            child=os.open(part,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=directory)
            os.close(directory);directory=child
        fd=os.open(parts[-1],os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK,dir_fd=directory)
        with os.fdopen(fd,'rb') as f:
            StateStore._private(os.fstat(f.fileno()))
            raw=f.read(8193)
        if len(raw)>8192:raise Refused('credentials size exceeded')
        value=json.loads(raw)
        if not isinstance(value,dict):raise Refused('credentials object required')
        return value
    finally:os.close(directory)


class Transport:
    def __init__(self, provider):
        if provider not in ENDPOINTS:raise Refused('unsupported DNS provider')
        self.base=ENDPOINTS[provider]
        self.local_test=False

    @classmethod
    def loopback_test(cls, base):
        u=urlsplit(base)
        if u.scheme!='http' or u.hostname!='127.0.0.1' or not u.port or u.path or u.username or u.query or u.fragment:
            raise Refused('loopback test endpoint required')
        obj=cls('cloudflare');obj.base=base;obj.local_test=True
        return obj

    def request(self, method, path, headers, body=''):
        if not path.startswith('/') or path.startswith('//') or any(ord(c)<33 or ord(c)>126 for c in path) or '#' in path:
            raise Refused('invalid DNS API path')
        u=urlsplit(self.base)
        conn=(http.client.HTTPConnection(u.hostname,u.port,timeout=5) if self.local_test else
              http.client.HTTPSConnection(u.hostname,u.port,timeout=5,context=getattr(self,'context',None) or ssl.create_default_context()))
        deadline=time.monotonic()+10
        try:
            conn.request(method,u.path+path,body=body.encode(),headers=headers)
            response=conn.getresponse()
            if not 200<=response.status<300:
                raise Refused('DNS API HTTP '+str(response.status))
            raw=bytearray()
            while True:
                remaining=deadline-time.monotonic()
                if remaining<=0:raise Refused('DNS API deadline exceeded')
                if conn.sock:conn.sock.settimeout(min(5,remaining))
                chunk=response.read1(min(4096,65537-len(raw)))
                if not chunk:break
                raw.extend(chunk)
                if len(raw)>65536:raise Refused('DNS API response budget exceeded')
            return json.loads(raw)
        except Refused:raise
        except Exception:
            raise Refused('DNS API transport or response failure') from None
        finally:conn.close()


class Provider:
    def __init__(self, provider, zone, record, name, kind, ttl, credentials, transport=None):
        if provider not in ENDPOINTS:raise Refused('unsupported DNS provider')
        if not isinstance(name,str) or len(name)>253 or '.' not in name or any(
                not re.fullmatch(r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?',x) for x in name.split('.')):
            raise Refused('full DNS name required')
        if kind not in ('A','AAAA') or type(ttl) is not int or not 60<=ttl<=300:
            raise Refused('A/AAAA record and TTL60..300 required')
        if provider=='cloudflare':
            if any(not isinstance(x,str) or not re.fullmatch('[0-9a-f]{32}',x) for x in (zone,record)):
                raise Refused('exact Cloudflare zone and record identifiers required')
            keys={'token'};path=f'/zones/{zone}/dns_records/{record}'
        else:
            if not isinstance(zone,str) or not (name==zone or name.endswith('.'+zone)) or not re.fullmatch(r'[a-z0-9.-]+',zone):
                raise Refused('OVH zone must contain exact hostname')
            if not isinstance(record,str) or not re.fullmatch('[0-9]{1,20}',record):
                raise Refused('exact OVH record identifier required')
            keys={'application_key','application_secret','consumer_key'}
            path=f'/domain/zone/{zone}/record/{record}'
        if not isinstance(credentials,dict) or set(credentials)!=keys or any(
                not isinstance(v,str) or not 1<=len(v)<=512 or any(ord(c)<33 or ord(c)>126 for c in v)
                for v in credentials.values()):raise Refused('invalid private DNS credentials')
        self.provider,self.zone,self.record=provider,zone,record
        self.name,self.kind,self.ttl=name.lower(),kind,ttl
        self.credentials,self.path=credentials,path
        self.http=transport or Transport(provider)

    def _call(self, method, path, value=None, envelope=False):
        body='' if value is None else json.dumps(value,separators=(',',':'),allow_nan=False)
        headers={'Content-Type':'application/json','Accept':'application/json'}
        if self.provider=='cloudflare':
            headers['Authorization']='Bearer '+self.credentials['token']
        else:
            now=self.http.request('GET','/auth/time',{})
            if type(now) is not int or now<1:raise Refused('invalid OVH signing timestamp')
            c=self.credentials
            payload='+'.join((c['application_secret'],c['consumer_key'],method,self.http.base+path,body,str(now)))
            headers.update({'X-Ovh-Application':c['application_key'],'X-Ovh-Consumer':c['consumer_key'],
                'X-Ovh-Timestamp':str(now),'X-Ovh-Signature':'$1$'+hashlib.sha1(payload.encode()).hexdigest()})
        result=self.http.request(method,path,headers,body)
        if self.provider=='cloudflare':
            if not isinstance(result,dict) or result.get('success') is not True:
                raise Refused('Cloudflare rejected request')
            return result if envelope else result.get('result')
        return result

    def dedicated_hostname(self):
        """Refuse additional records of ANY type at the routing hostname.

        This is a bounded API inventory, not an atomic lock or public DNS check.
        Administrators must reserve the entire hostname for this controller.
        """
        if self.provider=='cloudflare':
            path=f'/zones/{self.zone}/dns_records?'+urlencode(
                {'name.exact':self.name,'page':1,'per_page':100})
            result=self._call('GET',path,envelope=True)
            records=result.get('result');info=result.get('result_info')
            if (not isinstance(records,list) or len(records)!=1 or not isinstance(info,dict)
                    or any(type(info.get(k)) is not int or info[k]!=1
                           for k in ('page','count','total_count','total_pages'))):
                raise Refused('dedicated DNS hostname inventory incomplete or conflicting')
            r=records[0]
            if (not isinstance(r,dict) or r.get('id')!=self.record
                    or r.get('name','').lower()!=self.name or r.get('type')!=self.kind
                    or r.get('proxied') is not False):
                raise Refused('dedicated DNS hostname record mismatch')
        else:
            sub='' if self.name==self.zone else self.name[:-(len(self.zone)+1)]
            records=self._call('GET',f'/domain/zone/{self.zone}/record?'+urlencode({'subDomain':sub}))
            if (not isinstance(records,list) or len(records)!=1
                    or type(records[0]) is not int or str(records[0])!=self.record):
                raise Refused('dedicated DNS hostname inventory incomplete or conflicting')

    def read(self):
        r=self._call('GET',self.path)
        if not isinstance(r,dict):raise Refused('DNS record missing')
        if self.provider=='cloudflare':
            valid=(r.get('id')==self.record and r.get('name','').lower()==self.name
                and r.get('type')==self.kind and r.get('proxied') is False)
            address=r.get('content')
        else:
            sub='' if self.name==self.zone else self.name[:-(len(self.zone)+1)]
            valid=(str(r.get('id'))==self.record and r.get('zone')==self.zone
                and r.get('subDomain')==sub and r.get('fieldType')==self.kind)
            address=r.get('target')
        if not valid:raise Refused('DNS record identity or direct routing mismatch')
        try:ip=ipaddress.ip_address(address)
        except (ValueError,TypeError):raise Refused('invalid DNS address') from None
        if (ip.version==4)!=(self.kind=='A'):raise Refused('DNS family mismatch')
        return str(ip),r.get('ttl')

    def publish(self, old_address, new_address, authority):
        """Explicit reconciliation can repeat this operation after a lost ACK.

        authority must prove exclusive writer/fenced peer; this is NOT a DNS CAS.
        No operation is sent when authority is absent. Readback is API-state only.
        """
        old,new=map(ipaddress.ip_address,(old_address,new_address))
        if old.version!=new.version or (new.version==4)!=(self.kind=='A'):
            raise Refused('DNS family mismatch')
        if authority() is not True:raise Refused('exclusive DNS writer authority required')
        self.dedicated_hostname()
        current,ttl=self.read()
        if current not in (str(old),str(new)):raise Refused('DNS changed outside this handover')
        if authority() is not True:raise Refused('DNS writer authority lost')
        if current!=str(new) or ttl!=self.ttl:
            if self.provider=='cloudflare':
                self._call('PATCH',self.path,{'content':str(new),'ttl':self.ttl})
            else:self._call('PUT',self.path,{'target':str(new),'ttl':self.ttl})
        if self.provider!='cloudflare':
            # Also refresh when the earlier PUT succeeded but its ACK/refresh was lost.
            if authority() is not True:raise Refused('DNS writer authority lost')
            self._call('POST',f'/domain/zone/{self.zone}/refresh')
        if authority() is not True:raise Refused('DNS writer authority lost')
        if self.read()!=(str(new),self.ttl):raise Refused('DNS API readback mismatch')
        self.dedicated_hostname()
        if authority() is not True:raise Refused('DNS writer authority lost')
        return {'name':self.name,'type':self.kind,'address':str(new),'ttl_seconds':self.ttl,
                'api_verified':True,'public_resolution_verified':False}


def configured_provider(config):
    """Build from validated administrator configuration; never issue a request."""
    from configuration import validate
    validate(config)
    dns=config['hub']['dns']
    if not config['hub']['enabled'] or dns['adapter'] not in ENDPOINTS:
        raise Refused('DNS provider is not enabled/configured')
    return Provider(dns['adapter'],dns['zone'],dns['record'],dns['name'],dns['record_type'],
                    dns['ttl_seconds'],private_credentials(dns['credentials_file']))
