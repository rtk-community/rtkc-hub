#!/usr/bin/env python3
"""Banc PC Station -> vrai caster C -> client Rover fourni. Boucle locale uniquement."""
import argparse
import importlib.util
import json
import socket
import subprocess
import tempfile
import threading
import time
import urllib.request
from pathlib import Path


def port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def crc(data):
    value = 0
    for b in data:
        value ^= b << 16
        for _ in range(8):
            value <<= 1
            if value & 0x1000000:
                value ^= 0x1864cfb
    return value


def frame(n):
    payload = b'\x43\x50' + n.to_bytes(4, 'big') + b'\0\0STATION-LOCAL-TEST'
    head = b'\xd3' + len(payload).to_bytes(2, 'big') + payload
    return head + crc(head).to_bytes(3, 'big')


def validate(data):
    sequence = []
    while data:
        assert len(data) >= 6 and data[0] == 0xd3, 'trame perdue ou dupliquee'
        n = int.from_bytes(data[1:3], 'big') & 1023
        raw, data = data[:n+6], data[n+6:]
        assert len(raw) == n+6 and crc(raw[:-3]) == int.from_bytes(raw[-3:], 'big'), 'CRC'
        counter = int.from_bytes(raw[5:9], 'big')
        assert raw == frame(counter), 'octets differents'
        sequence.append(counter)
    assert len(sequence) >= 20, 'pas assez de trames'
    assert sequence == list(range(sequence[0], sequence[0]+len(sequence))), 'trou ou doublon'
    return len(sequence)


def run(station, caster, rover, version, mode="normal", upstream=False):
    with tempfile.TemporaryDirectory(prefix='station-caster-local-') as temp:
        d = Path(temp)
        cp, hp = port(), port()
        source_port = cp
        proxy = None
        proxy_threads = []
        fragmented = [0]
        if mode == 'fragment':
            proxy = socket.socket()
            proxy.bind(('127.0.0.1',0)); proxy.listen(); proxy.settimeout(.2)
            source_port = proxy.getsockname()[1]

        listener = socket.socket()
        listener.bind(('127.0.0.1', 0)); listener.listen(); listener.settimeout(.2)
        rp = listener.getsockname()[1]
        stop = threading.Event()
        def receiver():
            while not stop.is_set():
                try: conn, _ = listener.accept()
                except socket.timeout: continue
                except OSError: break
                with conn:
                    for n in range(10000):
                        if stop.is_set(): break
                        try: conn.sendall(frame(n))
                        except OSError: break
                        stop.wait(.03)
        worker = threading.Thread(target=receiver, daemon=True); worker.start()
        def forward(src,dst):
            src.settimeout(.2)
            try:
                while not stop.is_set():
                    try: data=src.recv(4096)
                    except socket.timeout: continue
                    if not data: break
                    for i in range(0,len(data),3):
                        dst.sendall(data[i:i+3]); fragmented[0]+=1
                        time.sleep(.0001)
            except OSError: pass
            finally:
                try: dst.shutdown(socket.SHUT_WR)
                except OSError: pass
        def relay():
            while not stop.is_set():
                try: incoming,_=proxy.accept()
                except socket.timeout: continue
                except OSError: return
                with incoming, socket.create_connection(('127.0.0.1',cp),timeout=2) as outgoing:
                    reverse=threading.Thread(target=forward,args=(outgoing,incoming),daemon=True)
                    reverse.start(); forward(incoming,outgoing); reverse.join(timeout=2)
        if proxy:
            t=threading.Thread(target=relay,daemon=True); t.start(); proxy_threads.append(t)

        (d/'source.auth').write_text('TEST:TEST:local-test-only\n')
        (d/'host.auth').write_text('')
        (d/'blocklist').write_text('127.0.0.1 -1\n')
        (d/'sourcetable').write_text('STR;TEST;TEST;RTCM 3;1077;0;GPS;LOCAL;FRA;0;0;0;0;TEST;none;N;N;0;\nENDSOURCETABLE\n')
        admin_option = '' if upstream else '    no_adm: true\n'
        (d/'caster.yaml').write_text(f'''listen:
  - port: {cp}
    ip: 127.0.0.1
{admin_option}host_auth_file: {d}/host.auth
blocklist_file: {d}/blocklist
source_auth_file: {d}/source.auth
sourcetable_file: {d}/sourcetable
access_log: {d}/access.log
log: {d}/caster.log
log_level: INFO
''')
        (d/'password').write_text('wrong-test-password' if mode == 'bad-auth' else 'local-test-only'); (d/'password').chmod(0o600)
        (d/'station.toml').write_text(f'''[api]
listen = "127.0.0.1:{hp}"
[[pipeline]]
id = "test"
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rp}"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {source_port}
mountpoint = "TEST"
version = {version}
user = "TEST"
password_file = "password"
''')
        procs=[]
        def status():
            with urllib.request.urlopen(f'http://127.0.0.1:{hp}/api/status',timeout=2) as response:
                data=json.load(response)
            return data['pipelines'][0]['outputs'][0]

        with (d/'caster.out').open('wb') as cl, (d/'station.out').open('wb') as sl:
            try:
                procs.append(subprocess.Popen([caster,'-c',str(d/'caster.yaml')],stdout=cl,stderr=cl))
                time.sleep(.3)
                procs.append(subprocess.Popen([station,'--config',str(d/'station.toml')],stdout=sl,stderr=sl))
                deadline=time.monotonic()+15
                if mode == 'bad-auth':
                    while time.monotonic()<deadline:
                        try:
                            output=status()
                            if output['state']=='auth_refused': break
                        except (OSError, KeyError): pass
                        time.sleep(.1)
                    else: raise AssertionError('refus authentification absent')
                    retry=output['next_retry_ms']
                    assert retry-time.time()*1000 > 590_000, 'reprise trop rapide'
                    time.sleep(2)
                    assert status()['next_retry_ms']==retry, 'nouvelle tentative prématurée'
                    return {'version':version,'mode':mode,'auth_refused':True,'retry_min_s':590}

                while True:
                    assert all(p.poll() is None for p in procs), 'processus arrete: '+(d/'station.out').read_text(errors='replace')[-1000:]+(d/'caster.out').read_text(errors='replace')[-1000:]
                    try:
                        summary=rover.ntrip('127.0.0.1',cp,'TEST',0,0,secondes=2,sortie=str(d/'received.rtcm'))
                        break
                    except (ConnectionError,OSError):
                        if time.monotonic()>deadline: raise RuntimeError((d/'station.out').read_text(errors='replace')[-3000:]+(d/'caster.log').read_text(errors='replace')[-3000:])
                        time.sleep(.2)
                data=(d/'received.rtcm').read_bytes()
                count=validate(data)
                assert summary['trames']==count and summary['octets']==len(data), 'compteurs rover'
                if mode == 'reconnect':
                    procs[0].terminate(); procs[0].wait(timeout=3)
                    procs[0]=subprocess.Popen([caster,'-c',str(d/'caster.yaml')],stdout=cl,stderr=cl)
                    deadline=time.monotonic()+20
                    while True:
                        try:
                            rover.ntrip('127.0.0.1',cp,'TEST',0,0,secondes=2,sortie=str(d/'resumed.rtcm'))
                            count2=validate((d/'resumed.rtcm').read_bytes())
                            break
                        except (ConnectionError,OSError):
                            if time.monotonic()>deadline: raise
                            time.sleep(.2)
                    assert count2>=20
                if mode=='fragment': assert fragmented[0]>100, 'fragmentation non exercee'
                return {'version':version,'mode':mode,'frames':count,'bytes':len(data),'exact':True,'fragment_writes':fragmented[0]}
            finally:
                stop.set(); listener.close()
                for p in reversed(procs):
                    if p.poll() is None:
                        p.terminate()
                        try: p.wait(timeout=3)
                        except subprocess.TimeoutExpired: p.kill(); p.wait()
                worker.join(timeout=2)
                if proxy: proxy.close()
                for t in proxy_threads: t.join(timeout=2)


if __name__=='__main__':
    ap=argparse.ArgumentParser(); ap.add_argument('--station',required=True); ap.add_argument('--caster',required=True)
    ap.add_argument('--upstream', action='store_true', help='use the unpatched caster fixture')
    args=ap.parse_args()
    root=Path(__file__).resolve().parents[1]
    spec=importlib.util.spec_from_file_location('rover',root/'docs/rover/pack-api/exemples/rtkc_rover.py')
    rover=importlib.util.module_from_spec(spec); spec.loader.exec_module(rover)
    print(json.dumps([run(args.station,args.caster,rover,v,m,args.upstream) for v,m in [(1,'normal'),(2,'normal'),(2,'fragment'),(2,'reconnect'),(2,'bad-auth')]],indent=2))
