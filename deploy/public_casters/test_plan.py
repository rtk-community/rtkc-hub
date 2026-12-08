import unittest,json
from plan import render,Refused
class PlanTests(unittest.TestCase):
 def setUp(self):
  self.rows=[dict(id='pc_one',domain='one.example.org',plain_port=2101,tls_port=443,desired_state='enabled',revision=2),dict(id='pc_two',domain='two.example.org',plain_port=2102,tls_port=443,desired_state='enabled',revision=3)]
  self.alloc={'pc_one':dict(ingress=22001,admin=22002,termination=22003),'pc_two':dict(ingress=22004,admin=22005,termination=22006)}
  self.certs={'pc_one':2,'pc_two':3}
 def test_separate_instances_and_sni(self):
  p=render(self.rows,self.alloc,self.certs)
  for identity in self.alloc:
   c=json.loads(p['files'][identity+'/caster.json']);self.assertNotIn('proxy',c);self.assertIn('/'+identity+'/',c['sourcetable_file']);self.assertTrue(c['listen'][0]['no_adm']);self.assertEqual(c['listen'][1]['ip'],'127.0.0.1')
  self.assertIn('default "";',p['stream_include']);self.assertEqual(p['stream_include'].count('listen 443;'),1);self.assertFalse(p['activation_allowed']);self.assertIsNone(p['files']['pc_one/source.auth'])
 def test_suspended_has_no_listener(self):
  self.rows[0]['desired_state']='suspended';p=render(self.rows,self.alloc,self.certs);self.assertNotIn('one.example.org',p['stream_include']);self.assertNotIn('pc_one',p['revisions'])
 def test_order_independent_plan(self):
  self.assertEqual(render(self.rows,self.alloc,self.certs),render(list(reversed(self.rows)),self.alloc,self.certs))
 def test_certificate_must_match_revision(self):
  self.certs['pc_one']=1
  with self.assertRaises(Refused):render(self.rows,self.alloc,self.certs)
 def test_collisions_refused(self):
  for key in ['ingress','admin','termination']:
   old=self.alloc['pc_two'][key];self.alloc['pc_two'][key]=22001
   with self.assertRaises(Refused):render(self.rows,self.alloc,self.certs)
   self.alloc['pc_two'][key]=old
  self.rows[1]['tls_port']=22002
  with self.assertRaises(Refused):render(self.rows,self.alloc,self.certs)
 def test_injection_refused(self):
  for field,value in [('domain','x.org;evil'),('id','pc_../escape'),('revision',True),('plain_port',True)]:
   old=self.rows[0][field];self.rows[0][field]=value
   with self.assertRaises(Refused):render(self.rows,self.alloc,self.certs)
   self.rows[0][field]=old
  with self.assertRaises(Refused):render(self.rows,self.alloc,self.certs,root='/tmp/../escape')
if __name__=='__main__':unittest.main()
