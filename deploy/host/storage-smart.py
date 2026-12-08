#!/usr/bin/env python3
"""Read-only host SMART report, without serials, raw diagnostics or configuration.

No enable/disable, self-test, repair, mount or migration operation. The normal
host timer calls this collector; do not run the entire host maintenance script
as a diagnostic. A container can consume the sanitized report read-only.
"""
import hashlib,json,os,pathlib,re,selectors,subprocess,sys,tempfile,time

def health(raw,code):
    try:v=json.loads(raw)
    except ValueError:return 'unknown'
    if not isinstance(v,dict) or not isinstance(v.get('smart_status'),dict) or code<0 or code&7:return 'unknown'
    passed=v['smart_status'].get('passed')
    if passed is False:return 'failed'
    if passed is True:return 'warning' if code&248 else 'passed'
    return 'unknown'

def query(device, deadline):
    try:
        p=subprocess.Popen(['/usr/sbin/smartctl','-j','-H','-n','standby',device],stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
    except OSError:return 'unknown'
    raw=bytearray();sel=selectors.DefaultSelector();sel.register(p.stdout,selectors.EVENT_READ)
    try:
        while time.monotonic()<deadline:
            if not sel.select(max(0,deadline-time.monotonic())):return 'unknown'
            block=os.read(p.stdout.fileno(),4096)
            if not block:break
            raw.extend(block)
            if len(raw)>65536:return 'unknown'
        else:return 'unknown'
        code=p.wait(timeout=max(.001,deadline-time.monotonic()))
        return health(raw,code)
    except (OSError,ValueError,subprocess.TimeoutExpired):return 'unknown'
    finally:
        sel.close();p.stdout.close()
        if p.poll() is None:p.kill()
        p.wait()

def read(p):
    try:return p.read_text().strip()
    except OSError:return ''

def collect(sysroot=pathlib.Path('/sys/block'), probe=query, boot_id=None):
    boot=read(pathlib.Path('/proc/sys/kernel/random/boot_id')) if boot_id is None else boot_id
    generation=hashlib.sha256(boot.encode()).hexdigest() if boot else ''
    deadline=time.monotonic()+8;disks=[]
    try:entries=sorted(sysroot.iterdir())[:256]
    except OSError:entries=[]
    for p in entries:
        name=p.name
        if not re.fullmatch(r'[a-zA-Z0-9_-]+',name) or name.startswith(('loop','ram','zram','dm-','md')):continue
        if len(disks)>=32 or time.monotonic()>=deadline:break
        seq=read(p/'diskseq');dev=read(p/'dev');size=read(p/'size')
        if not seq.isdigit() or not re.fullmatch(r'\d+:\d+',dev) or not size.isdigit():continue
        # SD/eMMC generally do not implement ATA/NVMe SMART.
        health='unknown' if read(p/'device/type') in ('SD','MMC') else probe('/dev/'+name,min(deadline,time.monotonic()+2))
        if read(p/'diskseq')!=seq or read(p/'dev')!=dev:continue
        disks.append({'device':'/dev/'+name,'diskseq':seq,'dev_major_minor':dev,'size_bytes':int(size)*512,'smart':health})
    return {'schema':1,'boot_generation':generation,'captured_unix_s':int(time.time()),'disks':disks}

def write_report(directory,report):
    directory=pathlib.Path(directory)
    fd,name=tempfile.mkstemp(prefix='.smart-',dir=directory)
    try:
        with os.fdopen(fd,'w') as f:
            json.dump(report,f,allow_nan=False);f.flush();os.fsync(f.fileno())
        # Sanitized health only; host-agent user may read it, never write it.
        os.chmod(name,0o644);os.replace(name,directory/'storage-smart.json')
        d=os.open(directory,os.O_RDONLY|os.O_DIRECTORY)
        try:os.fsync(d)
        finally:os.close(d)
    finally:
        if os.path.exists(name):os.unlink(name)

if __name__=='__main__':
    if len(sys.argv)!=2:raise SystemExit('usage: storage-smart.py HOST_STATE_DIRECTORY')
    write_report(sys.argv[1],collect())
