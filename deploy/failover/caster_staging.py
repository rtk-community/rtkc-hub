"""Private candidate staging under the existing exclusive controller lock.

No active path changes, process execution, certificate validation or activation.
An interrupted intent stays blocked until explicit reconciliation.
"""
import hashlib,json,os,re,secrets
from state import StateStore
from controller import Refused

NAMES={'caster.json','host.auth','source.auth','sourcetable.dat','blocklist','fullchain.pem','privkey.pem'}
def stage(store,candidate):
    store._locked()
    state=store.load()
    if state!={'schema':1,'phase':'idle'}:raise Refused('staging reconciliation required')
    revisions=candidate.get('revisions');files=candidate.get('files')
    if not isinstance(revisions,dict) or not 1<=len(revisions)<=64 or not isinstance(files,dict):raise Refused('bounded candidate required')
    expected=set()
    for identity,revision in revisions.items():
        if not re.fullmatch(r'pc_[A-Za-z0-9_-]{1,64}',identity) or type(revision) is not int or revision<1:raise Refused('candidate identity required')
        expected.update(identity+'/'+name for name in NAMES)
    if set(files)!=expected:raise Refused('complete isolated files required')
    data={}
    for name,value in files.items():
        if not isinstance(value,str):raise Refused('unresolved private artifact')
        raw=value.encode()
        if len(raw)>16*1024*1024:raise Refused('artifact budget exceeded')
        data[name]=raw
    stream=candidate.get('stream_include')
    if not isinstance(stream,str) or len(stream.encode())>1024*1024:raise Refused('bounded stream candidate required')
    data['stream.conf']=stream.encode()
    if sum(map(len,data.values()))>64*1024*1024:raise Refused('candidate budget exceeded')
    manifest={n:{'bytes':len(b),'sha256':hashlib.sha256(b).hexdigest()} for n,b in sorted(data.items())}
    manifest_raw=(json.dumps(manifest,sort_keys=True,separators=(',',':'))+'\n').encode()
    digest=hashlib.sha256(manifest_raw).hexdigest();token=secrets.token_hex(16);pending='pending-'+token;final='prepared-'+token
    store.save({'schema':1,'phase':'preparing','candidate':final,'manifest_sha256':digest,'revisions':revisions})
    os.mkdir(pending,0o700,dir_fd=store.fd)
    fd=os.open(pending,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=store.fd)
    try:
        StateStore._private(os.fstat(fd),directory=True)
        for identity in sorted(revisions):os.mkdir(identity,0o700,dir_fd=fd)
        for name,raw in {**data,'MANIFEST.json':manifest_raw}.items():
            parts=name.split('/');parent=fd;child=None
            try:
                if len(parts)==2:
                    child=os.open(parts[0],os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd);parent=child
                leaf=os.open(parts[-1],os.O_WRONLY|os.O_CREAT|os.O_EXCL|os.O_NOFOLLOW,0o600,dir_fd=parent)
                with os.fdopen(leaf,'wb') as output:
                    StateStore._private(os.fstat(output.fileno()));output.write(raw);output.flush();os.fsync(output.fileno())
                os.fsync(parent)
            finally:
                if child is not None:os.close(child)
        os.fsync(fd);store._locked();os.rename(pending,final,src_dir_fd=store.fd,dst_dir_fd=store.fd);os.fsync(store.fd)
        store.save({'schema':1,'phase':'prepared','candidate':final,'manifest_sha256':digest,'revisions':revisions,'activation_allowed':False})
        return {'candidate':final,'manifest_sha256':digest,'activation_allowed':False}
    finally:os.close(fd)


def verify_prepared(store,current_revisions):
    """Read exact pinned artifacts; this is NOT certificate, nginx or deployment validation.

    The returned private bytes must never enter an API response or a log. A caller
    must obtain current_revisions from its own fresh database snapshot and perform
    another admission check at activation; these arguments confer no authority.
    """
    store._locked();state=store.load()
    if not isinstance(state,dict) or state.get('schema')!=1 or state.get('phase')!='prepared' or state.get('activation_allowed') is not False:
        raise Refused('prepared candidate required')
    revisions=state.get('revisions')
    if not isinstance(revisions,dict) or not 1<=len(revisions)<=64 or revisions!=current_revisions:raise Refused('candidate revision changed')
    for identity,revision in revisions.items():
        if not isinstance(identity,str) or not re.fullmatch(r'pc_[A-Za-z0-9_-]{1,64}',identity) or type(revision) is not int or revision<1:raise Refused('candidate identity required')
    name=state.get('candidate')
    if not isinstance(name,str) or not re.fullmatch(r'prepared-[0-9a-f]{32}',name):raise Refused('candidate path refused')
    def read(parent,leaf,budget):
        fd=os.open(leaf,os.O_RDONLY|os.O_NOFOLLOW|os.O_NONBLOCK,dir_fd=parent)
        with os.fdopen(fd,'rb') as f:
            before=os.fstat(f.fileno());StateStore._private(before)
            if before.st_size>budget:raise Refused('artifact budget exceeded')
            raw=f.read(budget+1);after=os.fstat(f.fileno())
            if len(raw)>budget or len(raw)!=before.st_size or (before.st_size,before.st_mtime_ns,before.st_ctime_ns)!=(after.st_size,after.st_mtime_ns,after.st_ctime_ns):raise Refused('artifact changed during read')
        return raw
    fd=os.open(name,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=store.fd)
    try:
        StateStore._private(os.fstat(fd),directory=True)
        if set(os.listdir(fd))!=set(revisions)|{'MANIFEST.json','stream.conf'}:raise Refused('unexpected candidate entry')
        raw=read(fd,'MANIFEST.json',131072)
        if hashlib.sha256(raw).hexdigest()!=state.get('manifest_sha256'):raise Refused('manifest digest mismatch')
        manifest=json.loads(raw)
        expected={'stream.conf'}|{identity+'/'+leaf for identity in revisions for leaf in NAMES}
        if not isinstance(manifest,dict) or set(manifest)!=expected:raise Refused('manifest entries mismatch')
        total=0
        for path,entry in manifest.items():
            if not isinstance(entry,dict) or set(entry)!={'bytes','sha256'} or type(entry['bytes']) is not int or not 0<=entry['bytes']<=(1024*1024 if path=='stream.conf' else 16*1024*1024) or not isinstance(entry['sha256'],str) or not re.fullmatch('[0-9a-f]{64}',entry['sha256']):raise Refused('invalid manifest entry')
            total+=entry['bytes']
        if total>64*1024*1024:raise Refused('candidate budget exceeded')
        data={'stream.conf':read(fd,'stream.conf',manifest['stream.conf']['bytes'])}
        for identity in sorted(revisions):
            child=os.open(identity,os.O_RDONLY|os.O_DIRECTORY|os.O_NOFOLLOW,dir_fd=fd)
            try:
                StateStore._private(os.fstat(child),directory=True)
                if set(os.listdir(child))!=NAMES:raise Refused('unexpected instance entry')
                for leaf in sorted(NAMES):
                    path=identity+'/'+leaf;data[path]=read(child,leaf,manifest[path]['bytes'])
            finally:os.close(child)
        for path,raw in data.items():
            if len(raw)!=manifest[path]['bytes'] or hashlib.sha256(raw).hexdigest()!=manifest[path]['sha256']:raise Refused('artifact digest mismatch')
        store._locked()
        if store.load()!=state:raise Refused('staging state changed')
        return data
    finally:os.close(fd)
