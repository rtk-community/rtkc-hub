import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time
import unittest
from controller import Controller,Refused
from management import ControllerService
from reporting import Reporter
from test_controller import Store,Adapter


class Management(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.root=Path(self.temp.name)
        for name in ('rpc','report'):(self.root/name).mkdir(mode=0o700)
        self.adapter=Adapter();self.controller=Controller('b','a',Store(),self.adapter,time.monotonic)
        self.obs=dict(peer_healthy=True,gateway_ok=True,local_healthy=True,local_recovery=True,
            wal_replay_complete=True,synchronous_history=True,private_files_match=True)
        self.reporter=Reporter(self.root/'report')
        self.service=ControllerService(self.controller,lambda:dict(self.obs),self.root/'rpc',self.reporter)
        self.stop=threading.Event();self.error=[]
        def run():
            try:self.service.run(self.stop)
            except BaseException as error:self.error.append(type(error).__name__)
        self.thread=threading.Thread(target=run);self.thread.start()

    def tearDown(self):
        self.stop.set();self.thread.join(timeout=5)
        self.assertFalse(self.thread.is_alive());self.assertEqual(self.error,[])
        self.service.close();self.reporter.close();self.temp.cleanup()

    def request(self,value):
        with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as s:
            s.settimeout(3);s.connect(str(self.root/'rpc/control.sock'))
            s.sendall(value if isinstance(value,bytes) else json.dumps(value).encode()+b'\n')
            raw=b''
            while b'\n' not in raw:raw+=s.recv(4096)
            return json.loads(raw)

    def test_status_is_private_readonly_and_report_is_written(self):
        status=self.request(dict(command='status'))
        self.assertTrue(status['ok']);self.assertEqual(status['status']['role'],'standby')
        self.assertEqual(self.adapter.calls,[])
        self.assertEqual(os.stat(self.root/'rpc/control.sock').st_mode & 0o777,0o600)
        self.assertEqual(json.loads((self.root/'report/state.json').read_text())['hub']['role'],'standby')

    def test_explicit_promotion_is_serialized_and_lost_ack_cannot_repeat(self):
        request=dict(command='promote',expected_generation=1)
        response=self.request(request)
        self.assertTrue(response['ok']);self.assertEqual(response['status']['role'],'active')
        self.assertFalse(self.request(request)['ok'])
        self.assertEqual(self.adapter.calls.count('promote_database'),1)
        self.assertLess(self.adapter.calls.index('fence'),self.adapter.calls.index('promote_database'))
        self.stop.set();self.thread.join(timeout=5)
        self.assertEqual(self.controller.state['role'],'blocked')
        self.assertIn('stop_services',self.adapter.calls)
        self.assertEqual(json.loads((self.root/'report/state.json').read_text())['hub']['role'],'blocked')

    def test_caller_cannot_supply_observations_or_commands(self):
        for request in (dict(command='promote',expected_generation=1,observation=self.obs),
                dict(command='promote',expected_generation=True),dict(command='promote',expected_generation=0),
                dict(command='shell',argv=['ignored']),dict(command='status',extra=True),b'x'*1025):
            self.assertFalse(self.request(request)['ok'])
        self.assertEqual(self.adapter.calls,[])

    def test_actual_observer_refusal_prevents_promotion(self):
        self.obs['wal_replay_complete']=False
        self.assertFalse(self.request(dict(command='promote',expected_generation=1))['ok'])
        self.assertEqual(self.adapter.calls,[])

    def test_failed_fencing_never_starts_services(self):
        self.adapter.proof=dict(peer='a',nonce='stale',isolated=True)
        self.assertFalse(self.request(dict(command='promote',expected_generation=1))['ok'])
        self.assertNotIn('promote_database',self.adapter.calls)
        self.assertEqual(self.request(dict(command='status'))['status']['role'],'blocked')

    def test_duplicate_owner_and_stale_socket_are_refused(self):
        with self.assertRaises((OSError,Refused)):
            ControllerService(self.controller,lambda:{},self.root/'rpc',self.reporter)
        other=self.root/'other';other.mkdir(mode=0o700)
        (other/'control.sock').write_text('not a socket')
        with self.assertRaises(Refused):ControllerService(self.controller,lambda:{},other,self.reporter)
        self.assertEqual((other/'control.sock').read_text(),'not a socket')

    @unittest.skipUnless(os.environ.get('HUBCTL_TEST_BINARY'),'compiled hubctl required')
    def test_real_cli_status_promote_and_no_duplicate_effect(self):
        binary=os.environ['HUBCTL_TEST_BINARY']
        env={'PATH':'/usr/bin:/bin','FAILOVER_CONTROL_SOCKET':str(self.root/'rpc/control.sock')}
        def call(*args):return subprocess.run([binary,'failover',*args],env=env,text=True,capture_output=True,timeout=5)
        status=call('status');self.assertEqual(status.returncode,0,status.stderr)
        generation=json.loads(status.stdout)['status']['generation']
        promoted=call('promote',str(generation));self.assertEqual(promoted.returncode,0,promoted.stderr)
        self.assertEqual(json.loads(promoted.stdout)['status']['role'],'active')
        self.assertNotEqual(call('promote',str(generation)).returncode,0)
        self.assertEqual(self.adapter.calls.count('promote_database'),1)
        link=self.root/'alias';link.symlink_to(self.root/'rpc',target_is_directory=True)
        env['FAILOVER_CONTROL_SOCKET']=str(link/'control.sock')
        self.assertNotEqual(call('status').returncode,0)

    @unittest.skipUnless(os.environ.get('HUBCTL_TEST_BINARY'),'compiled hubctl required')
    def test_real_cli_rejoin_requires_fresh_server_observations(self):
        self.adapter.proof=dict(peer='a',nonce='stale',isolated=True)
        self.assertFalse(self.request(dict(command='promote',expected_generation=1))['ok'])
        generation=self.request(dict(command='status'))['status']['generation']
        env={'PATH':'/usr/bin:/bin','FAILOVER_CONTROL_SOCKET':str(self.root/'rpc/control.sock')}
        args=[os.environ['HUBCTL_TEST_BINARY'],'failover','rejoin',str(generation)]
        self.assertNotEqual(subprocess.run(args,env=env,capture_output=True,timeout=5).returncode,0)
        self.obs.update(peer_primary=True,local_stopped=True,same_database_system=True)
        result=subprocess.run(args,env=env,text=True,capture_output=True,timeout=5)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(json.loads(result.stdout)['status']['role'],'standby')
        self.assertIn('rewind_to_peer',self.adapter.calls)


if __name__=='__main__':unittest.main()
