import contextlib,copy,pathlib,tempfile,unittest,subprocess,sys
from state import StateStore
from maintenance_jobs import ResourceJob,StorageJob,budget_valid

class ResourceAdapter:
    def __init__(self):self.events=[];self.authority=True;self.stop_ok=True;self.bad_limits=False;self.fail=None
    def exclusive(self):return contextlib.nullcontext()
    def authoritative(self):return self.authority
    def observe(self):return {'container_id':'a'*64,'service':'ginan','capacity':{'online_cpu_ids':[0,2,4,6],'memory_bytes':8*1024**3}}
    def event(self,name):
        self.events.append(name)
        if self.fail==name:raise OSError('synthetic lost acknowledgement')
    def close_publication(self):self.event('close');return True
    def stop(self,old):assert old=='a'*64;self.event('stop')
    def stopped(self,old):return self.stop_ok
    def recreate(self,old,budget):self.event('recreate');self.budget=copy.deepcopy(budget);return 'b'*64
    def start(self,new):assert new=='b'*64;self.event('start')
    def inspect(self,new):return {'container_id':new,'service':'ginan','running':True,'budget':{} if self.bad_limits else self.budget}

class Jobs(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=pathlib.Path(self.tmp.name);self.stores=[]
        self.store=self.journal('job');self.copy=self.journal('copy');self.budget={'cpus':2.,'memory_mib':4096,'cpuset':[0,2]}
    def journal(self,name):
        p=self.root/name;p.mkdir(mode=0o700);s=StateStore(str(p));s.save({'schema':1,'phase':'idle'});self.stores.append(s);return s
    def tearDown(self):
        for s in self.stores:s.close()
        self.tmp.cleanup()
    def test_resource_recreates_only_registered_ginan_and_does_not_publish(self):
        a=ResourceAdapter();r=ResourceJob(self.store,a).apply(1,self.budget)
        self.assertEqual(a.events,['close','stop','recreate','start']);self.assertEqual(r['phase'],'applied');self.assertFalse(r['publication_allowed'])
        with self.assertRaises(ValueError):ResourceJob(self.store,a).apply(1,self.budget)
    def test_resource_lost_ack_blocks_replay(self):
        for stage in ('close','stop','recreate','start'):
            with self.subTest(stage=stage):
                s=self.journal(stage);a=ResourceAdapter();a.fail=stage
                with self.assertRaises(OSError):ResourceJob(s,a).apply(1,self.budget)
                self.assertEqual(s.load()['phase'],'uncertain');events=a.events[:]
                with self.assertRaises(ValueError):ResourceJob(s,a).apply(2,self.budget)
                self.assertEqual(a.events,events)
    def test_stop_and_limit_proof_mandatory(self):
        a=ResourceAdapter();a.stop_ok=False
        with self.assertRaises(ValueError):ResourceJob(self.store,a).apply(1,self.budget)
        self.assertNotIn('recreate',a.events)
        a=ResourceAdapter();a.bad_limits=True;s=self.journal('limits')
        with self.assertRaises(ValueError):ResourceJob(s,a).apply(1,self.budget)
        self.assertEqual(s.load()['phase'],'uncertain')
    def test_capacity_and_authority_refuse_before_effect(self):
        a=ResourceAdapter();a.authority=False
        with self.assertRaises(ValueError):ResourceJob(self.store,a).apply(1,self.budget)
        self.assertEqual(a.events,[])
        for field,value in [('cpus',4),('cpus',float('nan')),('memory_mib',6145),('cpuset',[0,0]),('cpuset',[1])]:
            b={**self.budget,field:value}
            with self.assertRaises(ValueError):budget_valid(b,a.observe()['capacity'])
    def test_real_process_kill_keeps_intent_and_refuses_replay(self):
        for stage in ('stop','recreate'):
            with self.subTest(stage=stage):
                name='crash-'+stage;s=self.journal(name);s.close();self.stores.remove(s)
                script="""
import os,signal,sys
from state import StateStore
from maintenance_jobs import ResourceJob
from test_maintenance_jobs import ResourceAdapter
class Crash(ResourceAdapter):
 def event(self,name):
  super().event(name)
  if name==sys.argv[2]:os.kill(os.getpid(),signal.SIGKILL)
with StateStore(sys.argv[1]) as s:
 ResourceJob(s,Crash()).apply(1,{'cpus':2.,'memory_mib':4096,'cpuset':[0,2]})
"""
                result=subprocess.run([sys.executable,'-c',script,str(self.root/name),stage],cwd=pathlib.Path(__file__).parent,timeout=5,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
                self.assertEqual(result.returncode,-9)
                resumed=StateStore(str(self.root/name));self.stores.append(resumed)
                self.assertIn(resumed.load()['phase'],('intent','recreating'))
                a=ResourceAdapter()
                with self.assertRaises(ValueError):ResourceJob(resumed,a).apply(2,self.budget)
                self.assertEqual(a.events,[])
    def storage(self):
        root=self.root;source=root/'source';dest=root/'ssd';source.mkdir(mode=0o700);dest.mkdir(mode=0o700);(source/'sample').write_bytes(b'local synthetic data');(source/'sample').chmod(0o600)
        class Adapter:
            def __init__(self):self.events=[];self.stopped=False;self.bad=False;self.failure=None;self.path=source
            def exclusive(self,dataset):assert dataset=='archives';return contextlib.nullcontext()
            def resolve(self,dataset,target):
                assert dataset=='archives' and target=='ssd-one'
                return {'source':str(source),'destination':str(dest),'target_kind':'ssd','writable':True,'device_generation':'fixture-1'}
            def freeze(self,dataset):self.events.append('freeze');self.stopped=True
            def quiescent(self,dataset):return self.stopped and not self.bad
            def switch(self,dataset,selection,candidate):
                self.events.append('switch');self.path=dest/candidate
                if self.failure=='switch':raise OSError('lost switch acknowledgement')
            def location_matches(self,dataset,selection,candidate):return self.path==dest/candidate
            def resume(self,dataset):self.events.append('resume');self.stopped=False
            def healthy(self,dataset):return self.failure!='health'
        return Adapter(),source,dest
    def test_real_copy_verified_before_switch_and_source_retained(self):
        a,src,dst=self.storage();job=StorageJob(self.store,self.copy,a);p=job.preview('archives','ssd-one');r=job.apply(p['plan'],p['plan_sha256'])
        self.assertEqual(r['phase'],'applied');self.assertEqual(a.events,['freeze','switch','resume']);self.assertEqual((a.path/'sample').read_bytes(),(src/'sample').read_bytes());self.assertTrue(src.exists())
    def test_real_writer_gate_released_only_after_switch_before_restart(self):
        from storage_lease import provision, ProducerLease, MaintenanceGate
        a,src,dst=self.storage()
        directory=self.root/'leases';directory.mkdir(mode=0o700)
        for name in ('maintenance-gate','archives'):provision(str(directory),name)
        writer=[ProducerLease(str(directory),'archives')]
        held=[None];exclusive=[None]
        @contextlib.contextmanager
        def gate(dataset):
            with MaintenanceGate(str(directory)) as control:
                held[0]=control;exclusive[0]=None
                yield
            held[0]=None
        original_freeze=a.freeze
        def freeze(dataset):
            original_freeze(dataset);writer.pop().__exit__()
        def quiet(dataset):
            if exclusive[0] is None:exclusive[0]=held[0].stopped_dataset(dataset)
            exclusive[0].verify()
            with self.assertRaises(BlockingIOError):ProducerLease(str(directory),dataset)
            return True
        original_resume=a.resume
        def resume(dataset):
            self.assertIsNone(held[0])
            self.assertIn('switch',a.events)
            writer.append(ProducerLease(str(directory),dataset));original_resume(dataset)
        a.exclusive=gate;a.freeze=freeze;a.quiescent=quiet;a.resume=resume
        try:
            job=StorageJob(self.store,self.copy,a);p=job.preview('archives','ssd-one')
            self.assertEqual(job.apply(p['plan'],p['plan_sha256'])['phase'],'applied')
        finally:
            for lease in writer:lease.__exit__()

    def test_postgres_resume_failure_keeps_selected_copy_and_blocks_replay(self):
        from unittest.mock import Mock
        adapter, source, _ = self.storage()
        control, service = Mock(), Mock()
        control.data = str(source)
        control.clean.return_value = {"system_identifier": "123", "clean_shutdown": True}
        service.identifier = "123"
        selected = {"data_directory": str(source)}
        service.configuration.load.side_effect = lambda: dict(selected)
        service.switch.side_effect = lambda _, candidate: selected.update(data_directory=candidate)
        service.resume.side_effect = OSError("restart ACK lost")
        job = StorageJob(self.store, self.copy, adapter, postgres={"archives": (control, "123")},
                         postgres_services={"archives": service})
        preview = job.preview("archives", "ssd-one")
        service.prepare_switch.side_effect = PermissionError("selection guard not writable")
        with self.assertRaisesRegex(PermissionError, "selection guard not writable"):
            job.apply(preview["plan"], preview["plan_sha256"])
        self.assertEqual(adapter.events, [])
        self.assertEqual(self.store.load(), {"schema": 1, "phase": "idle"})
        service.prepare_switch.side_effect = None
        with self.assertRaisesRegex(OSError, "restart ACK lost"):
            job.apply(preview["plan"], preview["plan_sha256"])
        self.assertEqual(self.store.load()["last_phase"], "resuming")
        self.assertEqual(self.store.load()["phase"], "uncertain")
        self.assertNotEqual(selected["data_directory"], str(source))
        self.assertTrue(source.exists())
        self.assertEqual(adapter.events, ["freeze"])
        with self.assertRaises(ValueError):
            job.apply(preview["plan"], preview["plan_sha256"])
        service.resume.assert_called_once_with(selected["data_directory"])

    def test_registered_postgres_must_remain_clean_until_switch(self):
        a, source, destination = self.storage()
        class Control:
            data = str(source)
            stopped = False

            def clean(self, identifier):
                if not self.stopped:
                    raise ValueError('cluster running')
                return {'system_identifier': identifier, 'clean_shutdown': True}

        control = Control()
        job = StorageJob(self.store, self.copy, a, postgres={'archives': (control, '123')})
        with self.assertRaises(ValueError):
            job.preview('archives', 'ssd-one')
        self.assertEqual(a.events, [])
        control.stopped = True
        preview = job.preview('archives', 'ssd-one')
        control.stopped = False
        with self.assertRaises(ValueError):
            job.apply(preview['plan'], preview['plan_sha256'])
        self.assertEqual(list(destination.iterdir()), [])
        self.assertEqual(a.events, ['freeze'])

    def test_storage_preview_expires_and_cannot_survive_restart(self):
        a,src,dst=self.storage();now=[10.];job=StorageJob(self.store,self.copy,a,clock=lambda:now[0]);p=job.preview('archives','ssd-one')
        now[0]=311.
        with self.assertRaises(ValueError):job.apply(p['plan'],p['plan_sha256'])
        now[0]=9.
        with self.assertRaises(ValueError):job.apply(p['plan'],p['plan_sha256'])
        now[0]=11.
        replacement=StorageJob(self.store,self.copy,a,clock=lambda:now[0])
        with self.assertRaises(ValueError):replacement.apply(p['plan'],p['plan_sha256'])
        self.assertEqual(a.events,[])
    def test_storage_stale_preview_does_not_switch(self):
        a,src,dst=self.storage();job=StorageJob(self.store,self.copy,a);p=job.preview('archives','ssd-one');(src/'sample').write_bytes(b'writer changed')
        with self.assertRaises(ValueError):job.apply(p['plan'],p['plan_sha256'])
        self.assertEqual(a.events,['freeze']);self.assertEqual(self.store.load()['phase'],'uncertain')
    def test_database_quiescence_required(self):
        a,src,dst=self.storage();a.bad=True;job=StorageJob(self.store,self.copy,a);p=job.preview('archives','ssd-one')
        with self.assertRaises(ValueError):job.apply(p['plan'],p['plan_sha256'])
        self.assertEqual(list(dst.iterdir()),[])
    def test_switch_lost_ack_never_resumes_or_retries(self):
        a,src,dst=self.storage();a.failure='switch';job=StorageJob(self.store,self.copy,a);p=job.preview('archives','ssd-one')
        with self.assertRaises(OSError):job.apply(p['plan'],p['plan_sha256'])
        self.assertEqual(a.events,['freeze','switch'])
        with self.assertRaises(ValueError):job.apply(p['plan'],p['plan_sha256'])
        self.assertTrue(src.exists());self.assertEqual(self.store.load()['phase'],'uncertain')

if __name__=='__main__':unittest.main()
