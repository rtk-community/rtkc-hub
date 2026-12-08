import hashlib
import json
import os
from pathlib import Path
import tempfile
import time
import unittest
from controller import Controller,Refused
from deployment import Runner,DeploymentAdapter,ComputeAdapter
from ginan_controller import GinanController
from test_controller import Store
from test_ginan_controller import Store as ComputeStore

FIXTURE='''#!/usr/bin/python3
import json,sys,time
q=json.load(sys.stdin)
c=json.load(open(q['configuration_file']))
with open(c['log'],'a') as f:f.write(q['operation']+'\\n')
mode=c['mode']
if mode=='timeout':time.sleep(5)
if mode=='oversize':sys.stdout.write('x'*65537);sys.exit(0)
if mode=='malformed':sys.stdout.write('private-fixture-value');sys.exit(0)
op=q['operation'];a=q['arguments']
r=True
if op=='observe':
 r={k:True for k in ['peer_healthy','gateway_ok','local_healthy','local_recovery','wal_replay_complete','synchronous_history','private_files_match','peer_primary','local_stopped','same_database_system']}
 r.update(replication_lag_seconds=0,file_sync_age_seconds=0)
if op in ('fence','verify_fence'):r=dict(a,isolated=True)
if op=='compute_fence':r=dict(a,stopped=True)
if op=='verify_products':r=False
if mode=='wrong_nonce':r['nonce']='stale'
if mode=='numeric':r=1
if mode=='failed_action':r=False
if mode=='bad_observation':r['local_recovery']=1
print(json.dumps(dict(schema=1,ok=True,result=r)))
'''


class Bridge(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.root=Path(self.temp.name)
        self.exe=self.root/'adapter';self.exe.write_text(FIXTURE);self.exe.chmod(0o700)
        self.config=self.root/'private.json';self.log=self.root/'operations'
        self.sha=hashlib.sha256(self.exe.read_bytes()).hexdigest()
    def tearDown(self):self.temp.cleanup()
    def runner(self,mode='ok',timeout=5):
        self.config.write_text(json.dumps(dict(mode=mode,log=str(self.log))));self.config.chmod(0o600)
        return Runner(self.exe,self.sha,self.config,timeout)
    def test_actual_subprocess_hub_order_and_typed_observations(self):
        with self.runner() as runner:
            adapter=DeploymentAdapter(runner)
            c=Controller('b','a',Store(),adapter,lambda:0)
            # DNS publication remains a separate mandatory adapter, not a bridge operation.
            class Route:
                def __getattr__(self,name):return getattr(adapter,name)
                def publish_address(self):pass
            c.io=Route();c.promote(adapter.observe())
            ops=self.log.read_text().splitlines()
            self.assertLess(ops.index('fence'),ops.index('verify_fence'))
            self.assertLess(ops.index('verify_fence'),ops.index('promote_database'))
            self.assertEqual(c.state['role'],'active')
    def test_actual_subprocess_compute_stays_cold_and_unpublished(self):
        with self.runner() as runner:
            c=GinanController(['a','b'],ComputeStore(),ComputeAdapter(runner))
            c.handover('a','a'*64,'b'*64)
            c.handover('b','a'*64,'b'*64)
            self.assertEqual(c.state['phase'],'converging')
            with self.assertRaises(Refused):c.admit(dict(c.state))
            self.assertFalse(c.accepts('a',1));self.assertFalse(c.accepts('b',2))
            ops=self.log.read_text().splitlines()
            self.assertLess(ops.index('compute_fence'),len(ops)-1)
            self.assertNotIn('allow_outputs',ops)
    def test_stale_fencing_evidence_is_refused_for_both_adapters(self):
        with self.runner('wrong_nonce') as runner:
            with self.assertRaises(Refused):DeploymentAdapter(runner).fence('a','n'*64)
            self.assertFalse(DeploymentAdapter(runner).verify_fence('a','n'*64))
            with self.assertRaises(Refused):ComputeAdapter(runner).fence_worker('a','n'*64)
    def test_false_action_and_numeric_success_are_refused(self):
        for mode in ('failed_action','numeric'):
            with self.runner(mode) as runner:
                with self.assertRaises(Refused):DeploymentAdapter(runner).start_services()
                with self.assertRaises(Refused):ComputeAdapter(runner).deny_outputs()
    def test_deadline_output_bound_and_errors_do_not_leak(self):
        for mode in ('timeout','oversize','malformed'):
            with self.runner(mode,.3 if mode=='timeout' else 5) as runner:
                start=time.monotonic()
                with self.assertRaises(Refused) as error:runner.call('observe')
                self.assertNotIn('private-fixture-value',str(error.exception))
                self.assertLess(time.monotonic()-start,3)
    def test_changed_executable_configuration_and_links_refused(self):
        with self.runner() as runner:
            self.config.write_text('{}')
            with self.assertRaises(Refused):runner.call('observe')
        with self.runner() as runner:
            self.exe.write_text(FIXTURE+'\n')
            with self.assertRaises(Refused):runner.call('observe')
        self.assertFalse(self.log.exists())
        link=self.root/'alias';link.symlink_to(self.exe)
        with self.assertRaises(OSError):Runner(link,self.sha,self.config)
        with self.assertRaises(Refused):Runner(self.exe,'0'*64,self.config)
    def test_bound_images_are_sealed_against_in_place_writes(self):
        with self.runner() as runner:
            for fd in (runner.image_fd,runner.config_fd):
                with self.assertRaises(OSError):os.pwrite(fd,b'changed',0)
                with self.assertRaises(OSError):os.ftruncate(fd,0)
            self.assertTrue(DeploymentAdapter(runner).services_healthy())
    def test_unknown_operations_and_invalid_observations_refused(self):
        with self.runner('bad_observation') as runner:
            with self.assertRaises(Refused):runner.call('shell')
            with self.assertRaises(Refused):DeploymentAdapter(runner).observe()
        self.assertEqual(self.log.read_text().splitlines(),['observe'])


if __name__=='__main__':unittest.main()
