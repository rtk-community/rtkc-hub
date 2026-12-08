"""Separate Hub/DNS and Ginan worker policies. No secret values or network calls."""
import ipaddress
import re


def exact(value, keys):
    if not isinstance(value, dict) or set(value) != set(keys):
        raise ValueError('unknown or missing configuration fields')


def identity(value):
    if not isinstance(value,str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,64}',value):
        raise ValueError('invalid identity')


def file_reference(value):
    if not isinstance(value,str) or not value.startswith('/') or '\x00' in value or '..' in value.split('/'):
        raise ValueError('absolute private file reference required')


def validate(config):
    exact(config, ['schema','hub','ginan'])
    if type(config['schema']) is not int or config['schema']!=1:
        raise ValueError('unsupported schema')
    hub=config['hub'];ginan=config['ginan']
    exact(hub,['enabled','nodes','dns','fencing','failure_seconds','synchronous_replication'])
    exact(ginan,['enabled','workers','failure_seconds','restart_policy','publication_policy'])
    if type(hub['enabled']) is not bool or type(ginan['enabled']) is not bool:
        raise ValueError('explicit boolean activation required')
    for section,field in [(hub,'nodes'),(ginan,'workers')]:
        if not isinstance(section[field],list) or len(section[field])!=2:
            raise ValueError('exactly two sites required')
        ids=set()
        for node in section[field]:
            exact(node,['id','address','ca_file'])
            identity(node['id'])
            if node['id'] in ids:raise ValueError('duplicate site identity')
            ids.add(node['id'])
            ipaddress.ip_address(node['address'])
            file_reference(node['ca_file'])
        if section[field][0]['address']==section[field][1]['address']:
            raise ValueError('distinct site addresses required')
        if type(section['failure_seconds']) is not int or not 30<=section['failure_seconds']<=300:
            raise ValueError('failure window must be 30..300 seconds')
    if hub['synchronous_replication'] is not True:
        raise ValueError('asynchronous replication cannot promise acknowledged-data preservation')
    dns=hub['dns']
    dns_keys=['name','ttl_seconds','adapter','credentials_file']
    if dns.get('adapter') in ('cloudflare','ovh-eu','ovh-ca','ovh-us'):
        dns_keys+=['zone','record','record_type']
    exact(dns,dns_keys)
    name=dns['name']
    if (not isinstance(name,str) or len(name)>253 or '.' not in name
            or any(not re.fullmatch(r'[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?',label) for label in name.split('.'))):
        raise ValueError('common DNS hostname required')
    try:ipaddress.ip_address(name)
    except ValueError:pass
    else:raise ValueError('DNS hostname cannot be a numeric address')
    if type(dns['ttl_seconds']) is not int or not 60<=dns['ttl_seconds']<=300:
        raise ValueError('DNS TTL must be 60..300 seconds; client cache delays still apply')
    if dns['adapter'] not in ('unconfigured','external','cloudflare','ovh-eu','ovh-ca','ovh-us'):
        raise ValueError('unsupported DNS adapter')
    if 'record_type' in dns:
        from dns_provider import Provider
        credentials=({'token':'configuration-validation'} if dns['adapter']=='cloudflare' else
            dict(application_key='validation',application_secret='validation',consumer_key='validation'))
        Provider(dns['adapter'],dns['zone'],dns['record'],name,dns['record_type'],dns['ttl_seconds'],credentials)
        expected=4 if dns['record_type']=='A' else 6
        if any(ipaddress.ip_address(node['address']).version!=expected for node in hub['nodes']):
            raise ValueError('both Hub addresses must match the dedicated DNS record family')
    file_reference(dns['credentials_file'])
    fencing=hub['fencing']
    exact(fencing,['adapter','credentials_file'])
    if fencing['adapter'] not in ('unconfigured','external'):
        raise ValueError('independent isolation adapter required')
    file_reference(fencing['credentials_file'])
    if hub['enabled'] and (fencing['adapter']=='unconfigured' or dns['adapter']=='unconfigured'):
        raise ValueError('configure independent isolation and DNS before activation')
    if ginan['restart_policy']!='cold' or ginan['publication_policy']!='qualified-current-generation-only':
        raise ValueError('only cold restart and qualified current-generation products are admitted')
    return config
