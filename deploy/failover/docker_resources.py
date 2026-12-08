"""Explicit local Docker backend for registered, isolated Ginan job containers.

No discovery by service name, no image pull, no publication authority. Combine
with the qualified site coordinator before enabling ResourceJob. Old containers
are retained. The fixture uses Debian sleep, never a GNSS engine or live feed.
"""
import http.client,json,os,re,socket,struct,uuid

class UnixHTTP(http.client.HTTPConnection):
    def __init__(self):super().__init__('localhost',timeout=15)
    def connect(self):
        self.sock=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM);self.sock.settimeout(self.timeout)
        self.sock.connect('/var/run/docker.sock')
        _,uid,_=struct.unpack('3i',self.sock.getsockopt(socket.SOL_SOCKET,socket.SO_PEERCRED,12))
        if uid not in (0,os.geteuid()):self.sock.close();raise ValueError('Docker peer refused')

class LocalDocker:
    def __init__(self,scope,image,command,container_id=None):
        if not isinstance(scope,str) or not re.fullmatch('[a-f0-9]{32}',scope):raise ValueError('explicit ownership scope required')
        if not isinstance(image,str) or not re.fullmatch('sha256:[a-f0-9]{64}',image):raise ValueError('pinned local image required')
        if not isinstance(command,list) or not command or len(command)>32 or any(not isinstance(x,str) or len(x)>1024 or '\0' in x for x in command):raise ValueError('bounded command required')
        self.scope,self.image,self.command,self.current=scope,image,command,container_id
    @staticmethod
    def request(method,path,body=None):
        c=UnixHTTP()
        try:
            raw=None if body is None else json.dumps(body,separators=(',',':')).encode()
            c.request(method,'/v1.41'+path,raw,{'Content-Type':'application/json'})
            r=c.getresponse();data=r.read(1048577)
            if len(data)>1048576 or r.status not in (200,201,204,304):raise ValueError('Docker operation unconfirmed')
            return json.loads(data) if data else None
        finally:c.close()
    def owned(self,identifier):
        if not isinstance(identifier,str) or not re.fullmatch('[0-9a-f]{64}',identifier):raise ValueError('exact container ID required')
        d=self.request('GET','/containers/'+identifier+'/json')
        if d.get('Id')!=identifier or d.get('Image')!=self.image or d.get('Config',{}).get('Labels',{}).get('io.rtkc.maintenance')!=self.scope or d['Config']['Labels'].get('com.docker.compose.service')!='ginan':raise ValueError('container ownership changed')
        if d.get('Config',{}).get('Cmd')!=self.command:raise ValueError('registered command changed')
        h=d['HostConfig']
        if h.get('NetworkMode')!='none' or h.get('Privileged') or d.get('Mounts') or not h.get('ReadonlyRootfs'):raise ValueError('unsupported container isolation')
        return d
    def observe(self):
        self.owned(self.current)
        online=[]
        for part in open('/sys/devices/system/cpu/online').read().strip().split(','):
            ends=part.split('-');start=int(ends[0]);end=int(ends[-1])
            if end<start or end-start>4096:raise ValueError('CPU observation invalid')
            online.extend(range(start,end+1))
        mem=next(int(x.split()[1])*1024 for x in open('/proc/meminfo') if x.startswith('MemTotal:'))
        return {'container_id':self.current,'service':'ginan','capacity':{'online_cpu_ids':online,'memory_bytes':mem}}
    def create(self,budget):
        h={'NetworkMode':'none','ReadonlyRootfs':True,'CapDrop':['ALL'],'SecurityOpt':['no-new-privileges:true'],'Memory':budget['memory_mib']*1048576,'NanoCpus':int(budget['cpus']*1000000000),'CpusetCpus':','.join(map(str,budget['cpuset'])),'RestartPolicy':{'Name':'no'}}
        d=self.request('POST','/containers/create?name=rtkc-maintenance-'+uuid.uuid4().hex,{'Image':self.image,'Cmd':self.command,'Labels':{'io.rtkc.maintenance':self.scope,'com.docker.compose.service':'ginan'},'HostConfig':h})
        identifier=d.get('Id');self.owned(identifier);return identifier
    def stop(self,identifier):self.owned(identifier);self.request('POST','/containers/'+identifier+'/stop?t=5')
    def stopped(self,identifier):return self.owned(identifier)['State']['Running'] is False
    def recreate(self,old,budget):
        if not self.stopped(old):raise ValueError('old container still running')
        return self.create(budget)
    def start(self,identifier):
        self.owned(identifier)
        self.request('POST','/containers/'+identifier+'/start')
        # Subsequent revisions must target the replacement, never the retained old ID.
        self.current=identifier
    def inspect(self,identifier):
        d=self.owned(identifier);h=d['HostConfig'];raw=h.get('CpusetCpus','')
        return {'container_id':identifier,'service':'ginan','running':d['State']['Running'] is True,'budget':{'cpus':h['NanoCpus']/1000000000,'memory_mib':h['Memory']//1048576,'cpuset':[] if not raw else [int(x) for x in raw.split(',')]}}
