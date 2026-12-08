import copy
import unittest
from controller import Refused
from ginan_controller import GinanController


class Store:
    def __init__(self):self.state=dict(schema=1,kind='ginan',generation=0,worker=None,phase='idle')
    def load(self):return copy.deepcopy(self.state)
    def save(self,s):self.state=copy.deepcopy(s)


class Adapter:
    def __init__(self):self.calls=[];self.authority=True;self.qualified=False;self.stop=True
    def hub_is_authoritative(self):return self.authority
    def deny_outputs(self):self.calls.append('deny')
    def fence_worker(self,worker,nonce):
        self.calls.append('stop:'+worker)
        return dict(worker=worker,nonce=nonce,stopped=self.stop)
    def start_cold(self,worker,generation,*args):self.calls.append('start:'+worker)
    def verify_products(self,evidence):return self.qualified
    def allow_outputs(self,worker,generation):self.calls.append('allow:'+worker)


class ComputeHandover(unittest.TestCase):
    def setUp(self):
        self.store,self.io=Store(),Adapter()
        self.c=GinanController(['europe','pacific'],self.store,self.io)

    def ready(self):
        self.io.qualified=True
        self.c.admit({k:self.c.state[k] for k in ('worker','generation','configuration_sha256','products_sha256')})

    def test_cold_start_never_publishes_without_qualification(self):
        self.c.handover('europe','a'*64,'b'*64)
        self.assertEqual(self.c.state['phase'],'converging')
        with self.assertRaises(Refused):self.c.admit(dict(self.c.state,score=100))
        self.assertFalse(self.c.accepts('europe',1))
        self.ready();self.assertTrue(self.c.accepts('europe',1))

    def test_remote_handover_rejects_old_generation(self):
        self.c.handover('europe','a'*64,'b'*64);self.ready()
        self.c.handover('pacific','a'*64,'b'*64)
        self.assertFalse(self.c.accepts('europe',1))
        self.assertLess(self.io.calls.index('stop:europe'),self.io.calls.index('start:pacific'))
        self.ready()
        self.assertTrue(self.c.accepts('pacific',2))
        self.assertFalse(self.c.accepts('pacific',1))

    def test_unverified_stop_refuses_new_worker(self):
        self.c.handover('europe','a'*64,'b'*64)
        self.io.stop=False
        with self.assertRaises(Refused):self.c.handover('pacific','a'*64,'b'*64)
        self.assertNotIn('start:pacific',self.io.calls)
        self.assertEqual(self.c.state['phase'],'blocked')

    def test_numeric_stop_flag_is_not_isolation_proof(self):
        self.c.handover('europe','a'*64,'b'*64)
        self.io.stop=1
        with self.assertRaises(Refused):self.c.handover('pacific','a'*64,'b'*64)
        self.assertNotIn('start:pacific',self.io.calls)
        self.assertEqual(self.c.state['phase'],'blocked')

    def test_standby_hub_cannot_control_compute(self):
        self.io.authority=False
        with self.assertRaises(Refused):self.c.handover('europe','a'*64,'b'*64)
        self.assertEqual(self.io.calls,[])

    def test_restart_closes_publication_until_reconciled(self):
        self.c.handover('europe','a'*64,'b'*64);self.ready()
        restarted=GinanController(['europe','pacific'],self.store,self.io)
        self.assertFalse(restarted.accepts('europe',1))
        self.assertEqual(self.io.calls[-1],'deny')

    def test_stale_products_and_changed_authority_rejected(self):
        self.c.handover('europe','a'*64,'b'*64)
        self.io.qualified=True
        with self.assertRaises(Refused):self.c.admit(dict(self.c.state,generation=0))
        self.io.authority=False
        with self.assertRaises(Refused):self.c.admit(dict(self.c.state))
        self.assertNotIn('allow:europe',self.io.calls)

    def test_corrupt_state_closes_authoritative_ingress(self):
        self.store.state['generation']=-1
        with self.assertRaises(Refused):GinanController(['europe','pacific'],self.store,self.io)
        self.assertEqual(self.io.calls,['deny'])

    def test_standby_does_not_touch_ingress_on_corrupt_state(self):
        self.io.authority=False; self.store.state=None
        with self.assertRaises(Refused):GinanController(['europe','pacific'],self.store,self.io)
        self.assertEqual(self.io.calls,[])

    def test_failed_handover_intent_disables_existing_admission(self):
        self.c.handover('europe','a'*64,'b'*64);self.ready()
        def disk_full(s):raise OSError('disk full')
        self.store.save=disk_full
        with self.assertRaises(OSError):self.c.handover('pacific','a'*64,'b'*64)
        self.assertFalse(self.c.accepts('europe',1))
        self.assertNotIn('start:pacific',self.io.calls)
        self.assertEqual(self.io.calls[-1],'deny')

    def test_failed_ingress_withdrawal_disables_local_admission(self):
        self.c.handover('europe','a'*64,'b'*64);self.ready()
        def unavailable():raise OSError('ingress unavailable')
        self.io.deny_outputs=unavailable
        with self.assertRaises(OSError):self.c.handover('pacific','a'*64,'b'*64)
        self.assertFalse(self.c.accepts('europe',1))

    def test_authority_changed_during_product_validation(self):
        self.c.handover('europe','a'*64,'b'*64)
        def changed(e):self.io.authority=False;return True
        self.io.verify_products=changed
        with self.assertRaises(Refused):self.c.admit(dict(self.c.state))
        self.assertNotIn('allow:europe',self.io.calls)
        self.assertEqual(self.c.state['phase'],'blocked')

    def test_failed_publishing_commit_never_opens_ingress(self):
        self.c.handover('europe','a'*64,'b'*64)
        def disk_full(s):raise OSError('disk full')
        self.store.save=disk_full;self.io.qualified=True
        with self.assertRaises(OSError):self.c.admit(dict(self.c.state))
        self.assertFalse(self.c.accepts('europe',1))
        self.assertNotIn('allow:europe',self.io.calls)

    def test_publication_failure_disables_local_admission(self):
        self.c.handover('europe','a'*64,'b'*64)
        def unavailable(*args):raise OSError('ingress unavailable')
        self.io.allow_outputs=unavailable;self.io.qualified=True
        with self.assertRaises(OSError):self.c.admit(dict(self.c.state))
        self.assertFalse(self.c.accepts('europe',1))
        self.assertEqual(self.c.state['phase'],'blocked')

    def test_nonstructured_evidence_is_refused(self):
        self.c.handover('europe','a'*64,'b'*64)
        with self.assertRaises(Refused):self.c.admit(None)

    def test_boolean_or_float_generation_never_reaches_product_verifier(self):
        self.c.handover('europe','a'*64,'b'*64)
        def unexpected(_):self.fail('invalid generation reached product verifier')
        self.io.verify_products=unexpected
        for generation in (True,1.0,'1',None):
            with self.subTest(generation=generation),self.assertRaises(Refused):
                self.c.admit(dict(self.c.state,generation=generation))
        self.assertNotIn('allow:europe',self.io.calls)

    def test_noninteger_schema_fails_closed(self):
        for schema in (True,1.0,'1'):
            store=Store();store.state['schema']=schema;adapter=Adapter()
            with self.subTest(schema=schema),self.assertRaises(Refused):
                GinanController(['europe','pacific'],store,adapter)
            self.assertEqual(adapter.calls,['deny'])

    def monitoring(self,delay=30):
        self.now=0
        self.c=GinanController(['europe','pacific'],self.store,self.io,lambda:self.now,delay)
        self.c.handover('europe','a'*64,'b'*64);self.ready()
        return dict(worker='europe',generation=1,report_verified=True,gateway_ok=True,
            worker_healthy=False,standby='pacific',standby_ready=True,
            configuration_sha256='a'*64,products_sha256='b'*64)

    def test_automatic_worker_takeover_obeys_configured_window(self):
        obs=self.monitoring(45)
        for t in range(0,45,5):self.now=t;self.c.tick(obs)
        self.assertNotIn('start:pacific',self.io.calls)
        self.now=45;self.c.tick(obs)
        self.assertEqual(self.c.state['worker'],'pacific')
        self.assertEqual(self.c.state['phase'],'converging')
        self.assertFalse(self.c.accepts('europe',1))
        self.assertFalse(self.c.accepts('pacific',2))

    def test_unknown_or_stale_reports_cannot_trigger_takeover(self):
        obs=self.monitoring()
        for key,value in [('worker','pacific'),('generation',0),('report_verified',False),
                          ('gateway_ok',False),('worker_healthy',None)]:
            for t in range(0,40,5):self.now+=5;self.c.tick(dict(obs,**{key:value}))
        self.assertNotIn('start:pacific',self.io.calls)

    def test_monitor_suspension_requires_new_continuous_failure_window(self):
        obs=self.monitoring()
        for t in (0,5,10,15,20,100,105,110):self.now=t;self.c.tick(obs)
        self.assertNotIn('start:pacific',self.io.calls)

    def test_ready_standby_and_identical_inputs_are_mandatory(self):
        obs=self.monitoring()
        for t in range(0,30,5):self.now=t;self.c.tick(obs)
        self.now=30
        with self.assertRaises(Refused):self.c.tick(dict(obs,products_sha256='c'*64))
        self.assertNotIn('start:pacific',self.io.calls)

    def test_nonfinite_clock_and_invalid_window_refused(self):
        obs=self.monitoring()
        self.now=float('nan')
        with self.assertRaises(Refused):self.c.tick(obs)
        for delay in (0,True,301):
            with self.assertRaises(Refused):GinanController(['europe','pacific'],self.store,self.io,failure_seconds=delay)


if __name__=='__main__':unittest.main()
