"""Explicit first-install journal provisioning. Never grants serving authority.

Only a brand-new root can be created. Existing or partial installations are never
reset. No adapter, database, service, DNS API or worker process is contacted.
"""
import argparse
import ipaddress
import json
import os
from pathlib import Path
import re
from configuration import identity
from controller import Refused
from state import StateStore


def new_root(path):
    path=Path(path)
    if not path.is_absolute() or '..' in path.parts or len(path.parts)<3:
        raise Refused('absolute new installation root required')
    parent=os.open('/',os.O_RDONLY|os.O_DIRECTORY)
    try:
        for component in path.parts[1:-1]:
            child=os.open(component,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
            os.close(parent);parent=child
        os.mkdir(path.name,mode=0o700,dir_fd=parent)  # Existing means refusal, even empty.
        os.fsync(parent)
        fd=os.open(path.name,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
        try:
            os.fchmod(fd,0o700)
            for name in ('controller','dns','management','report'):
                os.mkdir(name,mode=0o700,dir_fd=fd)
            os.fsync(fd)
        finally:os.close(fd)
    finally:os.close(parent)
    return path


def initialize_hub(root,node,peer,local_address,peer_address,dns_name,generation):
    identity(node);identity(peer)
    if node==peer:raise Refused('distinct node identities required')
    local=ipaddress.ip_address(local_address);remote=ipaddress.ip_address(peer_address)
    if local==remote or local.version!=remote.version:
        raise Refused('distinct same-family node addresses required')
    if (not isinstance(dns_name,str) or len(dns_name)>253 or '.' not in dns_name
            or any(not re.fullmatch(r'[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?',x)
                   for x in dns_name.split('.'))):
        raise Refused('common DNS hostname required')
    try:ipaddress.ip_address(dns_name)
    except ValueError:pass
    else:raise Refused('numeric DNS name refused')
    if type(generation) is not int or generation<1:raise Refused('explicit initial generation required')
    path=new_root(root)
    # If a later write fails, leave partial files in place: no second bootstrap.
    with StateStore(path/'controller') as store:
        store.save(dict(schema=1,node=node,peer=peer,role='blocked',generation=generation,
                        reason='bootstrap_requires_review',events=[]))
    with StateStore(path/'dns') as store:
        store.save(dict(schema=1,kind='dns',phase='idle',name=dns_name,
                        record_type='A' if local.version==4 else 'AAAA',
                        old_address=str(remote),new_address=str(local)))
    return dict(schema=1,node=node,peer=peer,role='blocked',deployment_qualified=False,
                directories={name:str(path/name) for name in ('controller','dns','management','report')})


def main():
    parser=argparse.ArgumentParser(description='Provision a NEW private Hub journal, blocked by default')
    for name in ('root','node','peer','local-address','peer-address','dns-name'):
        parser.add_argument('--'+name,required=True)
    parser.add_argument('--generation',type=int,required=True)
    args=parser.parse_args()
    try:
        result=initialize_hub(args.root,args.node,args.peer,args.local_address,
                              args.peer_address,args.dns_name,args.generation)
        print(json.dumps(result));return 0
    except Exception:
        print('Initialization refused or incomplete; preserve existing files for review.')
        return 1


if __name__=='__main__':raise SystemExit(main())
