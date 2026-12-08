import os,subprocess,tempfile,unittest
from pathlib import Path
from certificates import verify_certificate,CertificateRefused
class Certificates(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory(prefix='certificate-fixture-');cls.root=Path(cls.tmp.name)
  def run(*args):subprocess.run(['openssl',*args],cwd=cls.root,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=10)
  run('req','-x509','-newkey','rsa:2048','-nodes','-subj','/CN=Local Fixture CA','-days','30','-keyout','ca.key','-out','ca.pem')
  for name,days,san in [('good','30',True),('soon','1',True),('cnonly','30',False),('expired','-1',True)]:
   run('req','-new','-newkey','rsa:2048','-nodes','-subj','/CN=caster.example.org','-keyout',name+'.key','-out',name+'.csr')
   args=['x509','-req','-in',name+'.csr','-CA','ca.pem','-CAkey','ca.key','-CAcreateserial','-days',days,'-out',name+'.pem']
   if san:
    (cls.root/'san.ext').write_text('subjectAltName=DNS:caster.example.org\n');args+=['-extfile','san.ext']
   run(*args)
  cls.trust=(cls.root/'ca.pem').read_text()
 @classmethod
 def tearDownClass(cls):cls.tmp.cleanup()
 def verify(self,name='good',**kwargs):return verify_certificate('caster.example.org',(self.root/(name+'.pem')).read_bytes(),(self.root/(name+'.key')).read_bytes(),trust_pem=self.trust,**kwargs)
 def test_valid_trusted_chain_and_renewal(self):
  result=self.verify();self.assertTrue(result['tls_verified']);self.assertFalse(result['renewal_due']);self.assertFalse(result['public_reachability_verified']);self.assertEqual(len(result['leaf_sha256']),64)
  self.assertTrue(self.verify('soon')['renewal_due'])
 def test_wrong_hostname(self):
  with self.assertRaises(CertificateRefused):verify_certificate('other.example.org',(self.root/'good.pem').read_bytes(),(self.root/'good.key').read_bytes(),trust_pem=self.trust)
 def test_untrusted_chain(self):
  with self.assertRaises(CertificateRefused):verify_certificate('caster.example.org',(self.root/'good.pem').read_bytes(),(self.root/'good.key').read_bytes())
 def test_wrong_key(self):
  with self.assertRaises(CertificateRefused):verify_certificate('caster.example.org',(self.root/'good.pem').read_bytes(),(self.root/'soon.key').read_bytes(),trust_pem=self.trust)
 def test_expired_refused(self):
  with self.assertRaises(CertificateRefused):self.verify('expired')
 def test_common_name_only_refused(self):
  with self.assertRaises(CertificateRefused):self.verify('cnonly')
 def test_invalid_and_oversized_refused(self):
  for chain,key in [(b'not certificate',b'not key'),(b'x'*65537,b'x'),(b'x',b'x'*16385)]:
   with self.assertRaises(CertificateRefused) as e:verify_certificate('caster.example.org',chain,key)
   self.assertNotIn('PRIVATE',str(e.exception));self.assertNotIn('BEGIN',str(e.exception))
if __name__=='__main__':unittest.main()
