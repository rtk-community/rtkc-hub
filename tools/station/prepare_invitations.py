#!/usr/bin/env python3
"""Offline invitation preparation. Linux private files; no network or receiver access."""
import argparse
import base64
import datetime as dt
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import ssl
import stat
import uuid
from urllib.parse import urlsplit

SCOPES = {'status:read', 'telemetry:write', 'reference:declare', 'metadata:write', 'operations:read', 'receiver:update'}
ID = re.compile(r'[A-Za-z0-9_-]{1,80}\Z')

def read_bounded(path, limit):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, 'rb') as f:
        m = os.fstat(f.fileno())
        if not stat.S_ISREG(m.st_mode) or m.st_size > limit:
            raise ValueError('regular bounded input required')
        data = f.read(limit + 1)
        if len(data) > limit:
            raise ValueError('input too large')
        return data

def validate(rows, url, ca, hours):
    parsed = urlsplit(url)
    if (parsed.scheme != 'https' or not parsed.hostname or parsed.username is not None
            or parsed.password is not None or parsed.path not in ('', '/') or parsed.query or parsed.fragment):
        raise ValueError('HTTPS origin without credentials required')
    try:
        ipaddress.ip_address(parsed.hostname)
    except ValueError:
        host=parsed.hostname
        if (len(host)>253 or '.' not in host or any(not re.fullmatch(
                r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?', label) for label in host.split('.'))):
            raise ValueError('numeric address or complete DNS hostname required')
    if parsed.port is not None and not 1 <= parsed.port <= 65535:
        raise ValueError('invalid port')
    ssl.create_default_context(cadata=ca)
    if not 1 <= hours <= 168 or not isinstance(rows, list) or not 1 <= len(rows) <= 10000:
        raise ValueError('1..10000 stations and 1..168 hours required')
    seen = set()
    for row in rows:
        if not isinstance(row, dict) or set(row) - {'station_id', 'pipeline', 'mountpoint', 'scopes'}:
            raise ValueError('unexpected inventory fields')
        for field in ('station_id', 'pipeline', 'mountpoint'):
            if not isinstance(row.get(field), str) or not ID.fullmatch(row[field]):
                raise ValueError('invalid inventory identity')
        if row['station_id'] in seen:
            raise ValueError('duplicate station identity')
        seen.add(row['station_id'])
        scopes = row.get('scopes', ['status:read'])
        if (not isinstance(scopes, list) or not scopes or any(not isinstance(s, str) or s not in SCOPES for s in scopes)
                or len(scopes) != len(set(scopes))):
            raise ValueError('invalid scopes')
    return url.rstrip('/')

def directory(path):
    """Retain every traversed directory; reject symbolic links including ancestors."""
    path = Path(os.path.abspath(path))
    fd = os.open('/', os.O_RDONLY | os.O_DIRECTORY)
    try:
        for part in path.parts[1:]:
            new = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = new
        return fd
    except BaseException:
        os.close(fd)
        raise

def prepare(rows, url, ca, output, hours=24):
    if os.name != 'posix':
        raise ValueError('run under Linux/WSL to enforce private file permissions')
    url = validate(rows, url, ca, hours)
    output = Path(os.path.abspath(output))
    parent = directory(output.parent)
    fd = None
    hashes = {}
    try:
        # Exclusive directory: never replace an earlier pack, including an incomplete one.
        os.mkdir(output.name, mode=0o700, dir_fd=parent)
        fd = os.open(output.name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
        os.fchmod(fd, 0o700)
        if stat.S_IMODE(os.fstat(fd).st_mode) != 0o700 or os.fstat(fd).st_uid != os.geteuid():
            raise ValueError('output filesystem must enforce private owned directories')
        def write(name, value):
            raw = (json.dumps(value, ensure_ascii=False, sort_keys=True, indent=2) + '\n').encode()
            leaf = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=fd)
            with os.fdopen(leaf, 'wb') as f:
                os.fchmod(f.fileno(), 0o600)
                if stat.S_IMODE(os.fstat(f.fileno()).st_mode) != 0o600 or os.fstat(f.fileno()).st_uid != os.geteuid():
                    raise ValueError('output filesystem must enforce private owned files')
                f.write(raw)
                f.flush()
                os.fsync(f.fileno())
            hashes[name] = hashlib.sha256(raw).hexdigest()
        until = (dt.datetime.now(dt.timezone.utc) + dt.timedelta(hours=hours)).isoformat()
        entries = []
        for row in rows:
            raw_secret = secrets.token_bytes(32)
            identity = 'si-' + uuid.uuid4().hex
            write(row['station_id'] + '.invitation.json', {
                'id': identity, 'station_id': row['station_id'], 'pipeline': row['pipeline'],
                'mountpoint': row['mountpoint'], 'url': url, 'ca_pem': ca,
                'secret': base64.b64encode(raw_secret).decode('ascii')})
            entries.append({'id': identity, 'station_id': row['station_id'], 'mountpoint': row['mountpoint'],
                            'secret_sha256': hashlib.sha256(raw_secret).hexdigest(),
                            'scopes': row.get('scopes', ['status:read']), 'expires_at': until})
        batches = []
        for start in range(0, len(entries), 100):
            name = f'batch-{start // 100:04d}.json'
            write(name, {'id': 'sb-' + uuid.uuid4().hex, 'entries': entries[start:start + 100]})
            batches.append(name)
        manifest = dict(hashes)
        os.fsync(fd)
        write('complete.json', {'schema': 1, 'stations': len(rows), 'batches': batches, 'sha256': manifest,
                               'expires_at': until, 'private_pack': True,
                               'instruction': 'Register batch files with Hub first. Distribute only each station own invitation. Never publish this directory.'})
        os.fsync(fd)
        os.fsync(parent)
        return {'stations': len(rows), 'batches': len(batches), 'complete': True}
    finally:
        if fd is not None:
            os.close(fd)
        os.close(parent)

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--inventory', required=True, type=Path)
    p.add_argument('--url', required=True)
    p.add_argument('--ca', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--hours', type=int, default=24)
    args = p.parse_args()
    try:
        result = prepare(json.loads(read_bounded(args.inventory, 2 * 1024 * 1024)), args.url,
                         read_bounded(args.ca, 65536).decode(), args.output, args.hours)
    except (OSError, ValueError, ssl.SSLError) as error:
        p.exit(1, f'Preparation refused ({type(error).__name__}); existing packs preserved.\n')
    print(json.dumps(result))
