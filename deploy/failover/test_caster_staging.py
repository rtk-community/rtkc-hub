import json,os,pathlib,tempfile,unittest
from unittest.mock import patch
from state import StateStore
from caster_staging import stage,NAMES
from controller import Refused
class Staging(unittest.TestCase):
 def setUp(self):
  self.tmp=tempfile.TemporaryDirectory();self.path=pathlib.Path(self.tmp.name);os.chmod(self.path,0o700);self.store=StateStore(str(self.path));self.store.save({'schema':1,'phase':'idle'})
  self.c={'revisions':{'pc_one':1},'files':{'pc_one/'+name:'SYNTHETIC ONLY' for name in NAMES},'stream_include':'# fixture\n'}
 def tearDown(self):self.store.close();self.tmp.cleanup()
 def test_private_prepared_not_active(self):
  r=stage(self.store,self.c);self.assertFalse(r['activation_allowed']);directory=self.path/r['candidate'];self.assertEqual(directory.stat().st_mode&0o777,0o700)
  for p in directory.rglob('*'):
   self.assertEqual(p.stat().st_mode&0o777,0o700 if p.is_dir() else 0o600)
  self.assertEqual(self.store.load()['phase'],'prepared');self.assertFalse((self.path/'active').exists())
  with self.assertRaises(Refused):stage(self.store,self.c)
 def test_incomplete_artifact_refused_before_intent(self):
  self.c['files']['pc_one/source.auth']=None
  with self.assertRaises(Refused):stage(self.store,self.c)
  self.assertEqual(self.store.load()['phase'],'idle')
 def test_traversal_refused(self):
  self.c['files']['../escape']='fixture'
  with self.assertRaises(Refused):stage(self.store,self.c)
  self.assertEqual(self.store.load()['phase'],'idle')
 def test_crash_keeps_intent_no_implicit_retry(self):
  with patch('caster_staging.os.rename',side_effect=OSError('fixture power interruption')):
   with self.assertRaises(OSError):stage(self.store,self.c)
  self.assertEqual(self.store.load()['phase'],'preparing')
  with self.assertRaises(Refused):stage(self.store,self.c)
  self.assertFalse(any(p.name.startswith('prepared-') for p in self.path.iterdir()))


class Verification(unittest.TestCase):
 setUp=Staging.setUp
 tearDown=Staging.tearDown
 def prepared(self):
  from caster_staging import verify_prepared
  r=stage(self.store,self.c);return self.path/r['candidate'],verify_prepared
 def test_exact_bytes_and_revision(self):
  directory,verify=self.prepared();result=verify(self.store,{'pc_one':1})
  self.assertEqual(result['pc_one/source.auth'],b'SYNTHETIC ONLY');self.assertEqual(self.store.load()['phase'],'prepared')
  for revisions in [{'pc_one':2},{},{'pc_one':1,'pc_other':1}]:
   with self.assertRaises(Refused):verify(self.store,revisions)
 def test_changed_artifact(self):
  directory,verify=self.prepared();(directory/'pc_one/source.auth').write_text('OTHER CONTENT')
  with self.assertRaises(Refused):verify(self.store,{'pc_one':1})
 def test_manifest_tampered(self):
  directory,verify=self.prepared();(directory/'MANIFEST.json').write_text('{}')
  with self.assertRaises(Refused):verify(self.store,{'pc_one':1})
 def test_symlink_file(self):
  directory,verify=self.prepared();target=directory/'pc_one/source.auth';target.unlink();target.symlink_to('host.auth')
  with self.assertRaises(OSError):verify(self.store,{'pc_one':1})
 def test_unexpected_entry(self):
  directory,verify=self.prepared();(directory/'pc_one/unexpected').write_text('fixture')
  with self.assertRaises(Refused):verify(self.store,{'pc_one':1})
 def test_permissions_and_hardlink(self):
  directory,verify=self.prepared();target=directory/'pc_one/source.auth';target.chmod(0o644)
  with self.assertRaises(ValueError):verify(self.store,{'pc_one':1})
  target.chmod(0o600);os.link(target,self.path/'outside-link')
  with self.assertRaises(ValueError):verify(self.store,{'pc_one':1})

if __name__=='__main__':unittest.main()
