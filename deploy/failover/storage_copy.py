"""Verified offline directory copy primitive; no service control or path switching.

Caller must hold the real dataset writer lock and quiesce every writer, including
PostgreSQL. A successful copy is not permission to switch a live service. Paths
come from an installation registry, never directly from a browser request.
"""
import hashlib
import json
import os
import secrets
import stat

from state import StateStore

MAX_ENTRIES = 100000
MAX_BYTES = 1024 ** 4


def open_directory(path):
    """Pin every path component without following a symlink."""
    if not os.path.isabs(path) or '..' in path.split('/'):
        raise ValueError('absolute ordinary directory required')
    fd = os.open('/', os.O_RDONLY | os.O_DIRECTORY)
    try:
        for component in path.split('/')[1:]:
            if not component:
                continue
            child = os.open(component, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = child
        st = os.fstat(fd)
        if st.st_uid != os.geteuid() or stat.S_IMODE(st.st_mode) & 0o022:
            raise ValueError('owned non-writable-by-others directory required')
        return fd
    except BaseException:
        os.close(fd)
        raise


def identity(st):
    return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns,
            stat.S_IMODE(st.st_mode), st.st_uid, st.st_gid)


def scan(fd, *, device=None, prefix='', budget=None):
    """Hash pinned ordinary files. Refuse links, devices and nested mounts."""
    if budget is None:
        budget = [0, 0]
    if device is None:
        device = os.fstat(fd).st_dev
    result = []
    before = os.fstat(fd)
    if os.listxattr(fd):
        raise ValueError('directory extended attributes require supported copier')
    # Reserve entries while enumerating, before materializing/sorting the directory.
    # The shared reservation includes siblings before recursive descent.
    names = []
    with os.scandir(fd) as entries:
        for entry in entries:
            budget[0] += 1
            if budget[0] > MAX_ENTRIES:
                raise ValueError('entry budget exceeded')
            names.append(entry.name)
    for name in sorted(names):
        st = os.stat(name, dir_fd=fd, follow_symlinks=False)
        if st.st_dev != device or st.st_uid != os.geteuid() or st.st_gid != os.getegid() or stat.S_IMODE(st.st_mode) & 0o7022:
            raise ValueError('mount or unowned/writable entry refused')
        rel = prefix + name
        if stat.S_ISDIR(st.st_mode):
            child = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            try:
                if identity(os.fstat(child)) != identity(st):
                    raise ValueError('directory changed')
                result.append({'path': rel, 'kind': 'directory', 'mode':stat.S_IMODE(st.st_mode),'mtime_ns':st.st_mtime_ns})
                result.extend(scan(child, device=device, prefix=rel+'/', budget=budget))
            finally:
                os.close(child)
        elif stat.S_ISREG(st.st_mode) and st.st_nlink == 1:
            leaf = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=fd)
            try:
                if identity(os.fstat(leaf)) != identity(st):
                    raise ValueError('file changed')
                digest = hashlib.sha256()
                count = 0
                while block := os.read(leaf, 1024*1024):
                    count += len(block)
                    budget[1] += len(block)
                    if budget[1] > MAX_BYTES or count > st.st_size:
                        raise ValueError('byte budget or file growth')
                    digest.update(block)
                if count != st.st_size or identity(os.fstat(leaf)) != identity(st):
                    raise ValueError('file changed during scan')
                # ACLs/xattrs require an explicit preservation implementation, not silent loss.
                if os.listxattr(leaf):
                    raise ValueError('extended attributes require supported copier')
                result.append({'path':rel,'kind':'file','bytes':count,'sha256':digest.hexdigest(),'mode':stat.S_IMODE(st.st_mode),'mtime_ns':st.st_mtime_ns})
            finally:
                os.close(leaf)
        else:
            raise ValueError('link or special file refused')
    if identity(os.fstat(fd)) != identity(before):
        raise ValueError('directory changed during scan')
    return result


def child_parent(root, path):
    fd = os.dup(root)
    try:
        parts = path.split('/')
        for part in parts[:-1]:
            new = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = new
        return fd, parts[-1]
    except BaseException:
        os.close(fd)
        raise


def prepare_copy(store, source, destination, *, expected_manifest):
    """Consume an explicit idle journal; retain original and candidate on failure.

    expected_manifest binds the operator-confirmed preview. This does NOT prove
    stopped writers, SSD identity, database consistency or capacity reservation.
    Every one of those gates is mandatory in the future installation coordinator.
    """
    if store.load() != {'schema':1,'phase':'idle'}:
        raise ValueError('explicit reconciliation required')
    src = open_directory(source)
    dst = None
    candidate = None
    try:
        dst = open_directory(destination)
        # Independent paths only; never stage below the source tree.
        if os.path.commonpath([source,destination]) in (os.path.normpath(source),os.path.normpath(destination)):
            raise ValueError('overlapping directories refused')
        manifest = scan(src)
        raw = json.dumps(manifest, sort_keys=True, separators=(',',':')).encode()
        digest = hashlib.sha256(raw).hexdigest()
        if digest != expected_manifest:
            raise ValueError('preview no longer matches')
        total = sum(e.get('bytes',0) for e in manifest)
        free = os.fstatvfs(dst)
        if free.f_bavail * free.f_frsize < total + max(1024**3,total//10):
            raise ValueError('insufficient free space with reserve')
        name = 'storage-copy-' + secrets.token_hex(16)
        store.save({'schema':1,'phase':'copying','candidate':name,'manifest_sha256':digest,'activation_allowed':False})
        os.mkdir(name,0o700,dir_fd=dst)
        candidate = os.open(name,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=dst)
        for entry in manifest:
            parent, leaf = child_parent(candidate,entry['path'])
            try:
                if entry['kind']=='directory':
                    os.mkdir(leaf,0o700,dir_fd=parent)
                else:
                    source_parent, source_leaf = child_parent(src,entry['path'])
                    try:
                        inp=os.open(source_leaf,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK,dir_fd=source_parent)
                    finally:
                        os.close(source_parent)
                    out=None
                    try:
                        st=os.fstat(inp)
                        if not stat.S_ISREG(st.st_mode) or st.st_nlink!=1 or st.st_size!=entry['bytes']:
                            raise ValueError('source changed before copy')
                        out=os.open(leaf,os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600,dir_fd=parent)
                        count=0
                        while block:=os.read(inp,1024*1024):
                            count+=len(block)
                            if count>entry['bytes']:raise ValueError('source grew')
                            view=memoryview(block)
                            while view:
                                written=os.write(out,view)
                                if written<=0:raise OSError('short copy write')
                                view=view[written:]
                        os.fchmod(out,entry['mode']);os.utime(out,ns=(entry['mtime_ns'],entry['mtime_ns']));os.fsync(out)
                    finally:
                        os.close(inp)
                        if out is not None:os.close(out)
                os.fsync(parent)
            finally:
                os.close(parent)
        for entry in reversed(manifest):
            if entry['kind']=='directory':
                parent,leaf=child_parent(candidate,entry['path'])
                try:
                    child=os.open(leaf,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=parent)
                    try:os.fchmod(child,entry['mode']);os.utime(child,ns=(entry['mtime_ns'],entry['mtime_ns']));os.fsync(child)
                    finally:os.close(child)
                finally:os.close(parent)
        if scan(src)!=manifest or scan(candidate)!=manifest:
            raise ValueError('source or copied content verification failed')
        os.fsync(candidate);os.fsync(dst)
        store.save({'schema':1,'phase':'verified_copy','candidate':name,'manifest_sha256':digest,'bytes':total,'entries':len(manifest),'activation_allowed':False})
        return store.load()
    finally:
        os.close(src)
        if dst is not None:os.close(dst)
        if candidate is not None:os.close(candidate)
