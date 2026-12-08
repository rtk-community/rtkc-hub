"""Disposable PostgreSQL and actual Hub binary, loopback endpoints only."""
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


def port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1',0));return sock.getsockname()[1]


class HubFixture:
    def __init__(self):
        self.pg_bin=Path(os.environ['PAIRING_PG_BIN'])
        self.binary=Path(os.environ['PAIRING_HUB_BINARY'])
        self.temp=None;self.processes=[];self.handles=[]
        self.env=dict(PATH='/usr/bin:/bin',HOME='/tmp',LANG='C.UTF-8',
                      LD_LIBRARY_PATH=os.environ.get('PAIRING_PG_LIB',''))
    def __enter__(self):
        self.temp=tempfile.TemporaryDirectory(prefix='hub-catalogue-fixture-');self.root=Path(self.temp.name)
        self.pg_port,self.http_port,self.closed_port=port(),port(),port()
        try:
            subprocess.run([str(self.pg_bin/'initdb'),'-D',str(self.root/'data'),'--auth=trust',
                            '--no-locale','-E','UTF8'],env=self.env,stdout=subprocess.DEVNULL,
                           stderr=subprocess.PIPE,timeout=30,check=True)
            self.spawn([str(self.pg_bin/'postgres'),'-D',str(self.root/'data'),'-h','127.0.0.1',
                        '-p',str(self.pg_port),'-k',str(self.root)],self.env,'postgres')
            for _ in range(100):
                try:
                    if self.sql('SELECT 1')=='1':break
                except subprocess.SubprocessError:pass
                time.sleep(.1)
            else:raise RuntimeError('disposable database unavailable')
            user=subprocess.check_output(['id','-un'],text=True).strip()
            env={**self.env,'DATABASE_URL':f'postgres://{user}@127.0.0.1:{self.pg_port}/postgres',
                 'JWT_SECRET':'isolated-catalogue-fixture-only-000000000000000','ADMIN_PASSWORD':'fixture-only-password',
                 'MAPI_PASSWORD':'fixture-only-mapi','CASTER_HOST':'127.0.0.1','CASTER_PORT':str(self.closed_port),
                 'CASTER_ADM_PORT':str(self.closed_port),'UPSTREAM_HOST':'127.0.0.1','UPSTREAM_PORT':str(self.closed_port),
                 'HUB_BIND':f'127.0.0.1:{self.http_port}','WG_ENABLE':'0','VBS_ENABLE':'0','SURVEY_DOWNLOAD':'0',
                 'ANTHROPIC_API_URL':f'http://127.0.0.1:{self.closed_port}','HUB_STATION_HTTP':'loopback'}
            for key,name in [('CASTER_CONFIG_DIR','caster'),('HUB_ARCHIVE_DIR','archive'),('HUB_DECIPEDE_DIR','decipede'),
                             ('HUB_UPDATES_DIR','updates'),('HUB_TLS_DIR','tls'),('SURVEY_DIR','survey'),('WG_DIR','wg'),('VBS_CONFIG_DIR','vbs')]:
                (self.root/name).mkdir();env[key]=str(self.root/name)
            for key,name in [('SOURCETABLE_HEADER','header'),('BLOCKLIST_BASE','blocklist')]:
                (self.root/name).write_text('');env[key]=str(self.root/name)
            self.spawn([str(self.binary)],env,'hub')
            for _ in range(150):
                try:
                    code,data=self.request('/auth/login',body={'username':'admin','password':'fixture-only-password'})
                    if code==200:self.token=data['token'];return self
                except (OSError,ValueError):pass
                time.sleep(.1)
            raise RuntimeError('disposable Hub unavailable')
        except BaseException:self.__exit__(None,None,None);raise
    def spawn(self,args,env,name):
        handle=(self.root/(name+'.log')).open('wb');self.handles.append(handle)
        self.processes.append(subprocess.Popen(args,env=env,cwd=self.root,stdout=handle,stderr=subprocess.STDOUT))
    def sql(self,query):
        return subprocess.run([str(self.pg_bin/'psql'),'-X','-h','127.0.0.1','-p',str(self.pg_port),
            '-d','postgres','-v','ON_ERROR_STOP=1','-Atqc',query],env=self.env,stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,timeout=5,check=True).stdout.decode().strip()
    def request(self,path,body=None,token=None,method=None):
        headers={'Content-Type':'application/json'}
        if token:headers['Authorization']='Bearer '+token
        request=urllib.request.Request(f'http://127.0.0.1:{self.http_port}/api/v1'+path,
            data=None if body is None else json.dumps(body).encode(),headers=headers,method=method)
        try:
            with urllib.request.urlopen(request,timeout=5) as result:return result.status,json.loads(result.read())
        except urllib.error.HTTPError as error:return error.code,json.loads(error.read())
    def __exit__(self,*args):
        for process in reversed(self.processes):
            if process.poll() is None:
                process.terminate()
                try:process.wait(timeout=10)
                except subprocess.TimeoutExpired:process.kill();process.wait(timeout=5)
        for handle in self.handles:handle.close()
        if self.temp:self.temp.cleanup()
