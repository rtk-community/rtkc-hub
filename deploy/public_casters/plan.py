"""Build an isolated caster deployment candidate; never write, launch or activate it.

Allocation ports are supplied by the deployment owner, not discovered by binding.
The caller must pin that allocation and run nginx -t before an atomic activation.
"""
import json
import re

class Refused(ValueError):
    pass

def _port(value):
    if type(value) is not int or not 1024 <= value <= 65535:
        raise Refused('invalid allocated port')
    return value

def render(casters, allocations, certificate_ready, root='/var/lib/rtkc/public-casters'):
    if not re.fullmatch(r'/[a-zA-Z0-9_/-]+',root) or '..' in root.split('/'):
        raise Refused('fixed absolute deployment root required')
    if not isinstance(casters,list) or len(casters)>64:
        raise Refused('bounded caster catalogue required')
    ids=set();domains=set();ports=set();tls_ports=set();enabled=[]
    for c in casters:
        identity=c['id'];domain=c['domain']
        if not re.fullmatch(r'pc_[a-zA-Z0-9_-]{1,64}',identity) or identity in ids:
            raise Refused('invalid or duplicate identity')
        if len(domain)>253 or '.' not in domain or any(not re.fullmatch(r'[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?',v) for v in domain.split('.')) or domain in domains:
            raise Refused('invalid or duplicate domain')
        ids.add(identity);domains.add(domain)
        if c['desired_state'] not in ('enabled','suspended','absent'):
            raise Refused('invalid desired state')
        if type(c['revision']) is not int or c['revision']<1:
            raise Refused('invalid revision')
        if c['desired_state']!='enabled':continue
        plain=_port(c['plain_port']);tls=c['tls_port']
        if type(tls) is not int or not 1<=tls<=65535 or tls==80:
            raise Refused('invalid TLS port')
        a=allocations.get(identity)
        if not isinstance(a,dict) or set(a)!={'ingress','admin','termination'}:
            raise Refused('complete dedicated allocation required')
        own=[plain]+[_port(a[k]) for k in ('ingress','admin','termination')]
        if len(set(own))!=4 or set(own)&ports or tls in own or tls in ports or set(own)&tls_ports:
            raise Refused('listener collision')
        ports.update(own);tls_ports.add(tls)
        if type(certificate_ready.get(identity)) is not int or certificate_ready.get(identity)!=c['revision']:
            raise Refused('certificate evidence for exact desired revision required')
        enabled.append((c,a))
    files={};routes={p:[] for p in tls_ports};servers=[];revisions={}
    for c,a in sorted(enabled,key=lambda row:row[0]['id']):
        identity=c['id'];base=root+'/'+identity;revisions[identity]=c['revision']
        # No inherited global proxy, wildcard auth, VBS or shared sourcetable.
        config={'listen':[{'ip':'127.0.0.1','port':a['ingress'],'no_adm':True,'proxy_protocol':True},
                          {'ip':'127.0.0.1','port':a['admin']}],
                'trusted_http_proxy':['127.0.0.1/32'],
                'host_auth_file':base+'/host.auth','source_auth_file':base+'/source.auth',
                'sourcetable_file':base+'/sourcetable.dat','blocklist_file':base+'/blocklist',
                'access_log':'/dev/stdout','log':'/dev/stderr','log_level':'INFO','admin_user':'admin'}
        files[identity+'/caster.json']=json.dumps(config,sort_keys=True,indent=2)+'\n'
        # Inputs must be projected by a credential-aware DB snapshot exporter first.
        # Refuse missing artefacts rather than start with shared/global defaults.
        for name in ('host.auth','source.auth','sourcetable.dat','blocklist'):
            files[identity+'/'+name]=None
        routes[c['tls_port']].append(f"        {c['domain']} 127.0.0.1:{a['termination']};")
        servers.extend([
            f"    server {{ listen {c['plain_port']}; proxy_protocol on; proxy_pass 127.0.0.1:{a['ingress']}; proxy_timeout 1h; }}",
            f"    server {{ listen 127.0.0.1:{a['termination']} ssl proxy_protocol; set_real_ip_from 127.0.0.1; ssl_certificate {base}/fullchain.pem; ssl_certificate_key {base}/privkey.pem; ssl_protocols TLSv1.2 TLSv1.3; proxy_protocol on; proxy_pass 127.0.0.1:{a['ingress']}; proxy_timeout 1h; }}"])
    lines=['# Candidate stream configuration; validate nginx -t before activation.']
    for port in sorted(routes):
        # Empty upstream rejects unknown/no SNI; never route to an arbitrary caster.
        lines.extend([f'    map $ssl_preread_server_name $caster_route_{port} {{', '        default "";',*sorted(routes[port]),'    }',
            f'    server {{ listen {port}; ssl_preread on; proxy_protocol on; proxy_pass $caster_route_{port}; proxy_timeout 1h; }}'])
    lines.extend(servers)
    return {'files':files,'stream_include':'\n'.join(lines)+'\n','revisions':revisions,
            'activation_allowed':False,'requires':['private projected auth and sourcetables','certificate files matching evidence','nginx -t','exclusive deployment owner','verified transactional activation']}
